#include "ApexUpscaler.h"

#if PLATFORM_MAC

#include "ApexTypes.h"
#include "DynamicRHI.h"
#include "HAL/IConsoleManager.h"
#include "IMetalDynamicRHI.h"
#include "PixelFormat.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderTargetPool.h"
#include "RHICommandList.h"
#include "SceneView.h"
#include "SceneViewExtension.h"
#include "ScreenPass.h"
#include "ShaderParameterMacros.h"
#include "ShaderParameterStruct.h"
#include "TemporalUpscaler.h"

THIRD_PARTY_INCLUDES_START
#include <Metal/Metal.h>
#include <MetalFX/MetalFX.h>
THIRD_PARTY_INCLUDES_END

namespace
{
	TAutoConsoleVariable<int32> CVarMetalFX(TEXT("apex.Video.MetalFX"), 1,
		TEXT("1: reconstruct the 3D view with the MetalFX temporal scaler (macOS 14+). 0: Unreal's TSR."));
	TAutoConsoleVariable<float> CVarJitterSign(TEXT("apex.Video.MetalFX.JitterSign"), 1.f, TEXT("Diagnostic: sign of the jitter offset handed to MetalFX."), ECVF_RenderThreadSafe);
	TAutoConsoleVariable<float> CVarMotionSign(TEXT("apex.Video.MetalFX.MotionSign"), 1.f, TEXT("Diagnostic: sign of the motion vectors handed to MetalFX."), ECVF_RenderThreadSafe);

	std::atomic<float> GGpuMs{ 0.f };
	std::atomic<bool> GFailed{ false };

	const TCHAR* GUpscalerName = TEXT("ApexMetalFX");

	/** Motion in input pixels, from this pixel to where it was: object velocity where the engine wrote it, else camera
	 *  motion from depth. Mirrors DecodeVelocityFromTexture (gamma-encoded) in the engine's Common.ush. */
	NSString* const GMotionSource = @R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Params { float4 row0, row1, row2, row3; float2 size; float2 sign; };
kernel void apex_motion(texture2d<float, access::read> velocity [[texture(0)]], depth2d<float, access::read> depth [[texture(1)]],
	texture2d<float, access::write> motion [[texture(2)]], constant Params& P [[buffer(0)]], uint2 id [[thread_position_in_grid]])
{
	float2 ndc = (float2(id) + 0.5) / P.size * float2(2.0, -2.0) + float2(-1.0, 1.0);
	float2 v;   // clip-space xy travelled since the last frame
	float4 enc = velocity.read(id);
	if (enc.x > 0.0)
	{
		const float inv = 1.0 / (0.499 * 0.5);
		v = enc.xy * inv - 32767.0 / 65535.0 * inv;
		v = (v * abs(v)) * 0.5;
	}
	else
	{
		float z = depth.read(id);
		float4 prev = ndc.x * P.row0 + ndc.y * P.row1 + z * P.row2 + P.row3;
		v = ndc - prev.xy / max(prev.w, 1e-6);
	}
	motion.write(float4(v * float2(-0.5, 0.5) * P.size * P.sign, 0.0, 0.0), id);
}
)MSL";

	struct FMotionParams
	{
		float Rows[4][4];
		float Size[2];
		float Sign[2];
	};

	/** The scaler and its motion texture, kept with the view between frames. */
	class FMetalFXHistory final : public UE::Renderer::Private::ITemporalUpscaler::IHistory, public FRefCountedObject
	{
	public:
		virtual ~FMetalFXHistory() override
		{
			[Scaler release];
			[Motion release];
		}
		virtual const TCHAR* GetDebugName() const override { return GUpscalerName; }
		virtual uint64 GetGPUSizeBytes() const override { return uint64(OutSize.X) * OutSize.Y * 16; }
		virtual void AddRef() const override { FRefCountedObject::AddRef(); }
		virtual FReturnedRefCountValue Release() const override { return FRefCountedObject::Release(); }
		virtual FReturnedRefCountValue GetRefCount() const override { return FRefCountedObject::GetRefCount(); }

		id<MTLFXTemporalScaler> Scaler = nil;
		id<MTLTexture> Motion = nil;
		FIntPoint InExtent = FIntPoint(0, 0);
		FIntPoint OutSize = FIntPoint(0, 0);
		MTLPixelFormat ColorFormat = MTLPixelFormatInvalid;
		MTLPixelFormat DepthFormat = MTLPixelFormatInvalid;
		MTLPixelFormat OutFormat = MTLPixelFormatInvalid;
		bool bFresh = true;

		// Last frame's camera, for pixels the engine writes no velocity for.
		FMatrix PrevTranslatedViewProj = FMatrix::Identity;
		FVector PrevPreViewTranslation = FVector::ZeroVector;
		bool bHasCamera = false;
	};

	id<MTLComputePipelineState> MotionPipeline(id<MTLDevice> Device)
	{
		static id<MTLComputePipelineState> Pipeline = nil;
		static bool bTried = false;
		if (!bTried)
		{
			bTried = true;
			NSError* Error = nil;
			id<MTLLibrary> Library = [Device newLibraryWithSource:GMotionSource options:nil error:&Error];
			id<MTLFunction> Function = Library ? [Library newFunctionWithName:@"apex_motion"] : nil;
			Pipeline = Function ? [Device newComputePipelineStateWithFunction:Function error:&Error] : nil;
			if (!Pipeline)
			{
				UE_LOG(LogApex, Warning, TEXT("ApexUpscaler: motion kernel failed: %s"), Error ? *FString([Error localizedDescription]) : TEXT("?"));
			}
			[Function release];
			[Library release];
		}
		return Pipeline;
	}

	/** (Re)creates the scaler when a size or format changed. Submission thread, inside RHIRunOnQueue. */
	bool Prepare(FMetalFXHistory& H, id<MTLDevice> Device, id<MTLTexture> Color, id<MTLTexture> Depth, id<MTLTexture> Out)
	{
		const FIntPoint In(int32(Color.width), int32(Color.height));
		const FIntPoint OutSize(int32(Out.width), int32(Out.height));
		if (H.Scaler && H.InExtent == In && H.OutSize == OutSize && H.ColorFormat == Color.pixelFormat && H.DepthFormat == Depth.pixelFormat && H.OutFormat == Out.pixelFormat)
		{
			return true;
		}
		[H.Scaler release];
		[H.Motion release];
		H.Scaler = nil;
		H.Motion = nil;
		if (@available(macOS 14.0, *))
		{
			MTLFXTemporalScalerDescriptor* Desc = [[MTLFXTemporalScalerDescriptor alloc] init];
			Desc.colorTextureFormat = Color.pixelFormat;
			Desc.depthTextureFormat = Depth.pixelFormat;
			Desc.motionTextureFormat = MTLPixelFormatRG16Float;
			Desc.outputTextureFormat = Out.pixelFormat;
			Desc.inputWidth = In.X;
			Desc.inputHeight = In.Y;
			Desc.outputWidth = OutSize.X;
			Desc.outputHeight = OutSize.Y;
			Desc.autoExposureEnabled = NO;
			Desc.inputContentPropertiesEnabled = YES;
			Desc.inputContentMinScale = FMath::Max(1.f, [MTLFXTemporalScalerDescriptor supportedInputContentMinScaleForDevice:Device]);
			Desc.inputContentMaxScale = [MTLFXTemporalScalerDescriptor supportedInputContentMaxScaleForDevice:Device];
			H.Scaler = [Desc newTemporalScalerWithDevice:Device];
			[Desc release];
		}
		MTLTextureDescriptor* MotionDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG16Float width:In.X height:In.Y mipmapped:NO];
		MotionDesc.storageMode = MTLStorageModePrivate;
		MotionDesc.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | (H.Scaler ? H.Scaler.motionTextureUsage : 0);
		H.Motion = [Device newTextureWithDescriptor:MotionDesc];
		H.InExtent = In;
		H.OutSize = OutSize;
		H.ColorFormat = Color.pixelFormat;
		H.DepthFormat = Depth.pixelFormat;
		H.OutFormat = Out.pixelFormat;
		H.bFresh = true;
		UE_LOG(LogApex, Display, TEXT("ApexUpscaler: MetalFX %s, %dx%d (textures) -> %dx%d, formats %d/%d/%d, tracked %d%d%d, output usage 0x%x (needs 0x%x)"),
			H.Scaler ? TEXT("ready") : TEXT("FAILED"), In.X, In.Y, OutSize.X, OutSize.Y, int32(Color.pixelFormat), int32(Depth.pixelFormat), int32(Out.pixelFormat),
			int32(Color.hazardTrackingMode), int32(Depth.hazardTrackingMode), int32(Out.hazardTrackingMode), uint32(Out.usage), H.Scaler ? uint32(H.Scaler.outputTextureUsage) : 0u);
		return H.Scaler && H.Motion;
	}

	BEGIN_SHADER_PARAMETER_STRUCT(FApexMetalFXPass, )
		RDG_TEXTURE_ACCESS(Color, ERHIAccess::SRVCompute)
		RDG_TEXTURE_ACCESS(Depth, ERHIAccess::SRVCompute)
		RDG_TEXTURE_ACCESS(Velocity, ERHIAccess::SRVCompute)
		RDG_TEXTURE_ACCESS(Output, ERHIAccess::UAVCompute)
	END_SHADER_PARAMETER_STRUCT()

	class FMetalFXUpscaler final : public UE::Renderer::Private::ITemporalUpscaler
	{
	public:
		virtual const TCHAR* GetDebugName() const override { return GUpscalerName; }
		virtual float GetMinUpsampleResolutionFraction() const override { return 1.f / 3.f; }
		virtual float GetMaxUpsampleResolutionFraction() const override { return 1.f; }
		virtual ITemporalUpscaler* Fork_GameThread(const FSceneViewFamily& ViewFamily) const override { return new FMetalFXUpscaler(); }

		virtual FOutputs AddPasses(FRDGBuilder& GraphBuilder, const FSceneView& View, const FInputs& Inputs) const override
		{
			FOutputs Outputs;
			TRefCountPtr<FMetalFXHistory> History = static_cast<FMetalFXHistory*>(Inputs.PrevHistory.GetReference());
			const bool bNoHistory = !History.IsValid();
			if (bNoHistory)
			{
				History = new FMetalFXHistory();
			}
			const FIntPoint OutSize = Inputs.OutputViewRect.Size();

			// The output outlives the graph's transient heap: it is written by a command buffer the graph knows nothing of.
			FRDGTextureDesc OutDesc = FRDGTextureDesc::Create2D(OutSize, PF_FloatRGBA, FClearValueBinding::Black,
				TexCreate_ShaderResource | TexCreate_UAV | TexCreate_RenderTargetable);
			TRefCountPtr<IPooledRenderTarget> OutTarget;
			GRenderTargetPool.FindFreeElement(GraphBuilder.RHICmdList, Translate(OutDesc), OutTarget, TEXT("ApexMetalFX.Output"));
			FRDGTextureRef Output = GraphBuilder.RegisterExternalTexture(OutTarget);

			// Camera motion since the last frame, jitter removed on both ends.
			const FMatrix ViewProj = View.ViewMatrices.GetTranslatedViewMatrix() * View.ViewMatrices.ComputeProjectionNoAAMatrix();
			const FVector Translation = View.ViewMatrices.GetPreViewTranslation();
			FMatrix ClipToPrev = FMatrix::Identity;
			const bool bReset = bNoHistory || View.bCameraCut || !History->bHasCamera;
			if (!bReset)
			{
				// translated(prev) = world + prevTranslation = translated(cur) - curTranslation + prevTranslation
				ClipToPrev = ViewProj.Inverse() * FTranslationMatrix(History->PrevPreViewTranslation - Translation) * History->PrevTranslatedViewProj;
			}
			History->PrevTranslatedViewProj = ViewProj;
			History->PrevPreViewTranslation = Translation;
			History->bHasCamera = true;

			const FIntPoint InSize = Inputs.SceneColor.ViewRect.Size();
			FMotionParams Motion;
			for (int32 R = 0; R < 4; ++R)
			{
				for (int32 C = 0; C < 4; ++C)
				{
					Motion.Rows[R][C] = float(ClipToPrev.M[R][C]);
				}
			}
			const float MotionSign = CVarMotionSign.GetValueOnRenderThread();
			Motion.Size[0] = float(InSize.X);
			Motion.Size[1] = float(InSize.Y);
			Motion.Sign[0] = MotionSign;
			Motion.Sign[1] = MotionSign;
			const FVector2f Jitter = Inputs.TemporalJitterPixels * CVarJitterSign.GetValueOnRenderThread();

			FApexMetalFXPass* Pass = GraphBuilder.AllocParameters<FApexMetalFXPass>();
			Pass->Color = Inputs.SceneColor.Texture;
			Pass->Depth = Inputs.SceneDepth.Texture;
			Pass->Velocity = Inputs.SceneVelocity.Texture;
			Pass->Output = Output;
			GraphBuilder.AddPass(RDG_EVENT_NAME("MetalFX %dx%d -> %dx%d", InSize.X, InSize.Y, OutSize.X, OutSize.Y), Pass,
				ERDGPassFlags::Compute | ERDGPassFlags::NeverCull,
				[Pass, History, Motion, Jitter, InSize, bReset](FRHICommandListImmediate& RHICmdList)
			{
				// Work recorded so far goes to the queue first, then MetalFX's own command buffer, then the rest of the frame.
				id<MTLTexture> Color = (id<MTLTexture>)Pass->Color->GetRHI()->GetNativeResource();
				id<MTLTexture> Depth = (id<MTLTexture>)Pass->Depth->GetRHI()->GetNativeResource();
				id<MTLTexture> Velocity = (id<MTLTexture>)Pass->Velocity->GetRHI()->GetNativeResource();
				id<MTLTexture> Out = (id<MTLTexture>)Pass->Output->GetRHI()->GetNativeResource();
				[Color retain]; [Depth retain]; [Velocity retain]; [Out retain];
				RHICmdList.ImmediateFlush(EImmediateFlushType::FlushRHIThread, ERHISubmitFlags::SubmitToGPU);
				GetIMetalDynamicRHI()->RHIRunOnQueue([Color, Depth, Velocity, Out, History, Motion, Jitter, InSize, bReset](MTL::CommandQueue* Queue)
				{
					@autoreleasepool
					{
					id<MTLCommandQueue> Q = (id<MTLCommandQueue>)Queue;
					id<MTLComputePipelineState> Kernel = MotionPipeline(Q.device);
					if (Kernel && Prepare(*History, Q.device, Color, Depth, Out))
					{
						id<MTLCommandBuffer> Cmd = [Q commandBuffer];
						Cmd.label = @"ApexMetalFX";
						id<MTLComputeCommandEncoder> Enc = [Cmd computeCommandEncoder];
						[Enc setComputePipelineState:Kernel];
						[Enc setTexture:Velocity atIndex:0];
						[Enc setTexture:Depth atIndex:1];
						[Enc setTexture:History->Motion atIndex:2];
						[Enc setBytes:&Motion length:sizeof(Motion) atIndex:0];
						[Enc dispatchThreads:MTLSizeMake(InSize.X, InSize.Y, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
						[Enc endEncoding];

						id<MTLFXTemporalScaler> S = History->Scaler;
						S.colorTexture = Color;
						S.depthTexture = Depth;
						S.motionTexture = History->Motion;
						S.outputTexture = Out;
						S.inputContentWidth = InSize.X;
						S.inputContentHeight = InSize.Y;
						S.jitterOffsetX = Jitter.X;
						S.jitterOffsetY = Jitter.Y;
						S.motionVectorScaleX = 1.f;
						S.motionVectorScaleY = 1.f;
						S.depthReversed = YES;
						S.reset = (bReset || History->bFresh) ? YES : NO;
						[S encodeToCommandBuffer:Cmd];
						History->bFresh = false;
						[Cmd addCompletedHandler:^(id<MTLCommandBuffer> Done)
						{
							GGpuMs = float((Done.GPUEndTime - Done.GPUStartTime) * 1000.0);
							if (Done.error && !GFailed.exchange(true))
							{
								UE_LOG(LogApex, Warning, TEXT("ApexUpscaler: MetalFX command buffer failed (%s), back to TSR"), *FString([Done.error localizedDescription]));
							}
						}];
						[Cmd commit];
					}
					else
					{
						GFailed = true;
					}
					[Color release]; [Depth release]; [Velocity release]; [Out release];
					}
				}, /*bWaitForSubmission=*/false);
			});

			Outputs.FullRes = FScreenPassTexture(Output, FIntRect(FIntPoint::ZeroValue, OutSize));
			Outputs.NewHistory = History;
			return Outputs;
		}
	};

	class FApexUpscalerExtension final : public FSceneViewExtensionBase
	{
	public:
		FApexUpscalerExtension(const FAutoRegister& AutoRegister) : FSceneViewExtensionBase(AutoRegister) {}
		virtual void SetupViewFamily(FSceneViewFamily& InViewFamily) override {}
		virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override {}
		virtual void BeginRenderViewFamily(FSceneViewFamily& InViewFamily) override
		{
			if (InViewFamily.GetTemporalUpscalerInterface() || !ApexUpscaler::IsActive() || !InViewFamily.EngineShowFlags.AntiAliasing || InViewFamily.Views.Num() != 1)
			{
				return;
			}
			const FSceneView* View = InViewFamily.Views[0];
			if (!View || !View->bIsGameView || View->bIsSceneCapture || !View->State || View->AntiAliasingMethod != AAM_TSR
				|| View->PrimaryScreenPercentageMethod != EPrimaryScreenPercentageMethod::TemporalUpscale)
			{
				return;
			}
			InViewFamily.SetTemporalUpscalerInterface(new FMetalFXUpscaler());
		}
	};

	TSharedPtr<FApexUpscalerExtension, ESPMode::ThreadSafe> GExtension;
}

bool ApexUpscaler::IsSupported()
{
	static const bool bSupported = []
	{
		if (!IsRHIMetal())
		{
			return false;
		}
		if (@available(macOS 14.0, *))
		{
			return bool([MTLFXTemporalScalerDescriptor supportsDevice:(id<MTLDevice>)GetIMetalDynamicRHI()->RHIGetDevice()]);
		}
		return false;
	}();
	return bSupported;
}

bool ApexUpscaler::IsActive()
{
	return GExtension.IsValid() && !GFailed && CVarMetalFX.GetValueOnAnyThread() != 0;
}

float ApexUpscaler::LastGpuMs()
{
	return IsActive() ? GGpuMs.load() : 0.f;
}

void ApexUpscaler::Startup()
{
	if (!GExtension.IsValid() && GEngine && IsSupported())
	{
		GExtension = FSceneViewExtensions::NewExtension<FApexUpscalerExtension>();
		UE_LOG(LogApex, Display, TEXT("ApexUpscaler: MetalFX temporal scaler available"));
	}
}

#else

void ApexUpscaler::Startup() {}
bool ApexUpscaler::IsSupported() { return false; }
bool ApexUpscaler::IsActive() { return false; }
float ApexUpscaler::LastGpuMs() { return 0.f; }

#endif
