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

	TAutoConsoleVariable<int32> CVarAsyncSubmit(TEXT("apex.Video.MetalFX.AsyncSubmit"), 0,
		TEXT("1: hand MetalFX's command buffer to the queue without blocking the render thread. 0: flush the RHI thread first (one wait per frame)."), ECVF_RenderThreadSafe);
	TAutoConsoleVariable<int32> CVarForceFail(TEXT("apex.Video.MetalFX.ForceFail"), 0, TEXT("Diagnostic: 1 treats the next MetalFX command buffer as failed (tests the way back to TSR)."), ECVF_RenderThreadSafe);

	TAutoConsoleVariable<int32> CVarDilate(TEXT("apex.Video.MetalFX.Dilate"), 1,
		TEXT("1: pixels next to a nearer surface take that surface's depth and motion, so the outline of a car over fast road gathers samples. 0: raw."), ECVF_RenderThreadSafe);
	TAutoConsoleVariable<int32> CVarEdgeAA(TEXT("apex.Video.MetalFX.EdgeAA"), 1,
		TEXT("1: outlines between surfaces that move differently (no history to gather there) are smoothed within the frame before the upscale. 0: off."), ECVF_RenderThreadSafe);
	TAutoConsoleVariable<int32> CVarDebugView(TEXT("apex.Video.MetalFX.Debug"), 0,
		TEXT("Diagnostic: 1 shows the motion vectors (grey = still, 8 px full scale), 2 what is left of the frame after subtracting the last one moved along them (black = right)."), ECVF_RenderThreadSafe);

	std::atomic<float> GGpuMs{ 0.f };
	std::atomic<bool> GFailed{ false };

	const TCHAR* GUpscalerName = TEXT("ApexMetalFX");

	/**
	 * apex_motion: motion in input pixels, from this pixel to where it was: object velocity where the engine wrote it, else
	 * camera motion from depth. Mirrors DecodeVelocityFromTexture (gamma-encoded) in the engine's Common.ush. Depth and motion
	 * come from the nearest surface in the 3x3 around the pixel. MetalFX keeps no history where depth says "just uncovered",
	 * and with the jitter an outline pixel is uncovered every other frame: the hero car was drawn in raw 1.8-pixel steps.
	 *
	 * apex_edges: those same outlines still have only one frame's worth of samples on the side where road appears from behind
	 * the car, and MetalFX gathers little inside a car that shakes by half a pixel a frame. An edge search along the outline (the FXAA idea, on the colour difference across this very edge, so teal on grey
	 * works as well as black on white) turns its steps into coverage. Everything else is copied untouched.
	 */
	NSString* const GMotionSource = @R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Params { float4 row0, row1, row2, row3; float2 size; float2 sign; float4 opt; };
kernel void apex_motion(texture2d<float, access::read> velocity [[texture(0)]], depth2d<float, access::read> depth [[texture(1)]],
	texture2d<float, access::write> motion [[texture(2)]], texture2d<float, access::write> outDepth [[texture(3)]],
	constant Params& P [[buffer(0)]], uint2 id [[thread_position_in_grid]])
{
	uint2 at = id;
	float z = depth.read(id);
	if (P.opt.x > 0.0)
	{
		const int2 last = int2(P.size) - 1;
		for (int i = 0; i < 9; ++i)
		{
			const uint2 q = uint2(clamp(int2(id) + int2(i % 3, i / 3) - 1, int2(0), last));
			const float zq = depth.read(q);
			if (zq > z) { z = zq; at = q; }   // reversed depth: larger is nearer
		}
	}
	float2 ndc = (float2(at) + 0.5) / P.size * float2(2.0, -2.0) + float2(-1.0, 1.0);
	float2 v;   // clip-space xy travelled since the last frame
	// Before anything has moved the engine hands over a 1x1 stand-in instead of a velocity buffer.
	float4 enc = all(at < uint2(velocity.get_width(), velocity.get_height())) ? velocity.read(at) : float4(0.0);
	if (enc.x > 0.0)
	{
		const float inv = 1.0 / (0.499 * 0.5);
		v = enc.xy * inv - 32767.0 / 65535.0 * inv;
		v = (v * abs(v)) * 0.5;
	}
	else
	{
		float4 prev = ndc.x * P.row0 + ndc.y * P.row1 + z * P.row2 + P.row3;
		v = ndc - prev.xy / max(prev.w, 1e-6);
	}
	motion.write(float4(v * float2(-0.5, 0.5) * P.size * P.sign, 0.0, 0.0), id);
	outDepth.write(float4(z, 0.0, 0.0, 0.0), id);
}

static float3 shown(float3 c) { c = max(c, 0.0); return sqrt(c / (1.0 + max(c.r, max(c.g, c.b)))); }   // about as bright as it will look
kernel void apex_edges(texture2d<float, access::sample> t [[texture(0)]], texture2d<float, access::read> motion [[texture(1)]],
	texture2d<float, access::write> o [[texture(2)]], constant Params& P [[buffer(0)]], uint2 id [[thread_position_in_grid]])
{
	constexpr sampler ls(filter::linear, address::clamp_to_edge);
	const float3 M = t.read(id).rgb;
	const uint2 last = uint2(P.size) - 1;
	float2 a = motion.read(id).xy, b = a;
	for (int i = 0; i < 4; ++i)
	{
		const uint2 q = uint2(clamp(int2(id) + int2(i == 0 ? -2 : i == 1 ? 2 : 0, i == 2 ? -2 : i == 3 ? 2 : 0), int2(0), int2(last)));
		const float2 m = motion.read(q).xy;
		a = min(a, m); b = max(b, m);
	}
	const bool outline = P.opt.x > 1.5 || max(b.x - a.x, b.y - a.y) >= 1.5;   // 2: first frame after a cut, no history anywhere
	const float moves = outline ? 1.0 : smoothstep(0.04, 0.25, length(motion.read(id).xy));
	if (moves <= 0.0) { o.write(float4(M, 1.0), id); return; }   // stands still on the screen: enough samples gather by themselves

	const float2 px = 1.0 / float2(t.get_width(), t.get_height());
	const float2 uv = (float2(id) + 0.5) * px;
	auto T = [&](float2 d) { return shown(t.sample(ls, uv + d * px, level(0)).rgb); };
	const float3 cM = shown(M), cN = T(float2(0, -1)), cS = T(float2(0, 1)), cW = T(float2(-1, 0)), cE = T(float2(1, 0));
	float3 best = cN - cM, d = cS - cM;
	if (dot(d, d) > dot(best, best)) { best = d; }
	d = cW - cM; if (dot(d, d) > dot(best, best)) { best = d; }
	d = cE - cM; if (dot(d, d) > dot(best, best)) { best = d; }
	const float range = length(best);
	if (range < (outline ? 0.035 : 0.10)) { o.write(float4(M, 1.0), id); return; }
	const float3 ax = best / range;
	auto L = [&](float2 e) { return dot(T(e), ax); };
	const float lM = dot(cM, ax), lN = dot(cN, ax), lS = dot(cS, ax), lW = dot(cW, ax), lE = dot(cE, ax);
	const float lNW = L(float2(-1, -1)), lNE = L(float2(1, -1)), lSW = L(float2(-1, 1)), lSE = L(float2(1, 1));
	const float eH = abs(lNW + lSW - 2 * lW) + 2 * abs(lN + lS - 2 * lM) + abs(lNE + lSE - 2 * lE);
	const float eV = abs(lNW + lNE - 2 * lN) + 2 * abs(lW + lE - 2 * lM) + abs(lSW + lSE - 2 * lS);
	const bool h = eH >= eV;
	const float l1 = h ? lN : lW, l2 = h ? lS : lE;
	const bool first = abs(l1 - lM) >= abs(l2 - lM);
	const float grad = 0.25 * max(abs(l1 - lM), abs(l2 - lM));
	float2 across = h ? float2(0, 1) : float2(1, 0);
	if (first) { across = -across; }
	const float mid = 0.5 * ((first ? l1 : l2) + lM);
	const float2 along = h ? float2(1, 0) : float2(0, 1), base = across * 0.5;
	const float steps[8] = { 1.0, 1.0, 1.5, 2.0, 2.0, 3.0, 4.0, 8.0 };
	float p1 = 0.0, p2 = 0.0, e1 = 0.0, e2 = 0.0;
	bool r1 = false, r2 = false;
	for (int i = 0; i < 8 && !(r1 && r2); ++i)
	{
		if (!r1) { p1 += steps[i]; e1 = L(base - along * p1) - mid; r1 = abs(e1) >= grad; }
		if (!r2) { p2 += steps[i]; e2 = L(base + along * p2) - mid; r2 = abs(e2) >= grad; }
	}
	const bool near1 = p1 < p2;
	const bool good = ((near1 ? e1 : e2) < 0.0) != (lM - mid < 0.0);
	// Away from outlines only long clean edges (lamps, panel edges, neon, painted lines): asphalt grain stays as it is.
	const float off = good && (outline || p1 + p2 > 5.0) ? moves * (0.5 - min(p1, p2) / (p1 + p2)) : 0.0;
	o.write(float4(t.sample(ls, uv + across * off * px, level(0)).rgb, 1.0), id);
}

kernel void apex_debug(texture2d<float, access::sample> cur [[texture(0)]], texture2d<float, access::sample> prev [[texture(1)]],
	texture2d<float, access::read> motion [[texture(2)]], texture2d<float, access::write> o [[texture(3)]],
	constant Params& P [[buffer(0)]], uint2 id [[thread_position_in_grid]])
{
	constexpr sampler ls(filter::linear, address::clamp_to_edge);
	const float2 at = (float2(id) + 0.5) / float2(o.get_width(), o.get_height()) * P.size;
	const float2 m = motion.read(uint2(at)).xy;
	if (P.opt.y < 1.5) { o.write(float4(0.5 + m.x / 16.0, 0.5 + m.y / 16.0, 0.25, 1.0), id); return; }
	const float2 whole = float2(cur.get_width(), cur.get_height());
	const float3 a = shown(cur.sample(ls, at / whole, level(0)).rgb), b = shown(prev.sample(ls, (at + m + P.opt.zw) / whole, level(0)).rgb);
	o.write(float4(abs(a - b) * 2.0, 1.0), id);
}
)MSL";

	struct FMotionParams
	{
		float Rows[4][4];
		float Size[2];
		float Sign[2];
		float Opt[4] = { 0.f, 0.f, 0.f, 0.f };   // dilate, debug view, jitter now - jitter last frame
	};

	/**
	 * One scaler with its motion texture, for one set of sizes and formats; never changed after Create. Every command buffer
	 * that uses it holds a reference until the GPU has finished with it, so a resize, a camera cut or a closed view can drop
	 * the history at any moment.
	 */
	class FScalerSet final : public FRefCountedObject
	{
	public:
		virtual ~FScalerSet() override
		{
			[Scaler release];
			[Motion release];
			[NearDepth release];
			[Edges release];
			[LastColor release];
		}

		bool Matches(id<MTLTexture> Color, id<MTLTexture> Depth, id<MTLTexture> Out) const
		{
			return InExtent == FIntPoint(int32(Color.width), int32(Color.height)) && OutSize == FIntPoint(int32(Out.width), int32(Out.height))
				&& ColorFormat == Color.pixelFormat && DepthFormat == Depth.pixelFormat && OutFormat == Out.pixelFormat;
		}

		const void* User = nullptr;   // the view history it accumulated last; submission side only
		id<MTLFXTemporalScaler> Scaler = nil;
		id<MTLTexture> Motion = nil;
		id<MTLTexture> NearDepth = nil;    // dilated, R32F
		id<MTLTexture> Edges = nil;    // the colour with smoothed outlines
		id<MTLTexture> LastColor = nil;     // debug view only: the last frame's colour
		FIntPoint InExtent = FIntPoint(0, 0);
		FIntPoint OutSize = FIntPoint(0, 0);
		MTLPixelFormat ColorFormat = MTLPixelFormatInvalid;
		MTLPixelFormat DepthFormat = MTLPixelFormatInvalid;
		MTLPixelFormat OutFormat = MTLPixelFormatInvalid;
	};

	/** Kept with the view between frames. */
	class FMetalFXHistory final : public UE::Renderer::Private::ITemporalUpscaler::IHistory, public FRefCountedObject
	{
	public:
		virtual const TCHAR* GetDebugName() const override { return GUpscalerName; }
		virtual uint64 GetGPUSizeBytes() const override { return uint64(OutSize.X) * OutSize.Y * 16; }
		virtual void AddRef() const override { FRefCountedObject::AddRef(); }
		virtual FReturnedRefCountValue Release() const override { return FRefCountedObject::Release(); }
		virtual FReturnedRefCountValue GetRefCount() const override { return FRefCountedObject::GetRefCount(); }

		TRefCountPtr<FScalerSet> Set;        // submission side only (RHIRunOnQueue runs one at a time)
		FIntPoint OutSize = FIntPoint(0, 0); // render thread

		// Last frame's camera, for pixels the engine writes no velocity for. Render thread.
		FMatrix PrevTranslatedViewProj = FMatrix::Identity;
		FVector PrevPreViewTranslation = FVector::ZeroVector;
		FVector2f PrevJitter = FVector2f::ZeroVector;
		bool bHasCamera = false;
	};

	struct FKernels
	{
		id<MTLComputePipelineState> Motion = nil, Edges = nil, Debug = nil;
	};
	const FKernels& Kernels(id<MTLDevice> Device)
	{
		static FKernels K;
		static bool bTried = false;
		if (!bTried)
		{
			bTried = true;
			NSError* Error = nil;
			id<MTLLibrary> Library = [Device newLibraryWithSource:GMotionSource options:nil error:&Error];
			auto Make = [&](NSString* Name) -> id<MTLComputePipelineState>
			{
				id<MTLFunction> Function = Library ? [Library newFunctionWithName:Name] : nil;
				id<MTLComputePipelineState> Pipeline = Function ? [Device newComputePipelineStateWithFunction:Function error:&Error] : nil;
				if (!Pipeline)
				{
					UE_LOG(LogApex, Warning, TEXT("ApexUpscaler: kernel %s failed: %s"), *FString(Name), Error ? *FString([Error localizedDescription]) : TEXT("?"));
				}
				[Function release];
				return Pipeline;
			};
			K.Motion = Make(@"apex_motion");
			K.Edges = Make(@"apex_edges");
			K.Debug = Make(@"apex_debug");
			[Library release];
		}
		return K;
	}

	/** A scaler for these textures, or null. Submission side, inside RHIRunOnQueue. */
	TRefCountPtr<FScalerSet> CreateSet(id<MTLDevice> Device, id<MTLTexture> Color, id<MTLTexture> Depth, id<MTLTexture> Out)
	{
		TRefCountPtr<FScalerSet> Set = new FScalerSet();
		const FIntPoint In(int32(Color.width), int32(Color.height));
		const FIntPoint OutSize(int32(Out.width), int32(Out.height));
		bool bUsage = false;
		if (@available(macOS 14.0, *))
		{
			MTLFXTemporalScalerDescriptor* Desc = [[MTLFXTemporalScalerDescriptor alloc] init];
			Desc.colorTextureFormat = Color.pixelFormat;
			Desc.depthTextureFormat = MTLPixelFormatR32Float;   // our dilated copy
			Desc.motionTextureFormat = MTLPixelFormatRG16Float;
			Desc.outputTextureFormat = Out.pixelFormat;
			Desc.inputWidth = In.X;
			Desc.inputHeight = In.Y;
			Desc.outputWidth = OutSize.X;
			Desc.outputHeight = OutSize.Y;
			// Scene colour is scaled by the engine's exposure, which MetalFX knows nothing about: left at 1 it weighed lamps and dark
			// panel gaps wrongly (thin bright lines shrank, thin dark ones swelled) and dropped history it could have kept.
			Desc.autoExposureEnabled = YES;
			Desc.inputContentPropertiesEnabled = YES;
			Desc.inputContentMinScale = FMath::Max(1.f, [MTLFXTemporalScalerDescriptor supportedInputContentMinScaleForDevice:Device]);
			Desc.inputContentMaxScale = [MTLFXTemporalScalerDescriptor supportedInputContentMaxScaleForDevice:Device];
			Set->Scaler = [Desc newTemporalScalerWithDevice:Device];
			[Desc release];
			// The textures belong to the engine: MetalFX is only allowed to touch them the way they were created for.
			bUsage = Set->Scaler && (Color.usage & Set->Scaler.colorTextureUsage) == Set->Scaler.colorTextureUsage
				&& (Out.usage & Set->Scaler.outputTextureUsage) == Set->Scaler.outputTextureUsage && Out.storageMode == MTLStorageModePrivate;
		}
		MTLTextureDescriptor* MotionDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG16Float width:In.X height:In.Y mipmapped:NO];
		MotionDesc.storageMode = MTLStorageModePrivate;
		MotionDesc.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | (Set->Scaler ? Set->Scaler.motionTextureUsage : 0);
		Set->Motion = [Device newTextureWithDescriptor:MotionDesc];
		Set->Motion.label = @"ApexMetalFX.Motion";
		MotionDesc.pixelFormat = MTLPixelFormatR32Float;
		MotionDesc.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | (Set->Scaler ? Set->Scaler.depthTextureUsage : 0);
		Set->NearDepth = [Device newTextureWithDescriptor:MotionDesc];
		Set->NearDepth.label = @"ApexMetalFX.Depth";
		MotionDesc.pixelFormat = Color.pixelFormat;
		MotionDesc.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | (Set->Scaler ? Set->Scaler.colorTextureUsage : 0);
		Set->Edges = [Device newTextureWithDescriptor:MotionDesc];
		Set->Edges.label = @"ApexMetalFX.Edges";
		Set->InExtent = In;
		Set->OutSize = OutSize;
		Set->ColorFormat = Color.pixelFormat;
		Set->DepthFormat = Depth.pixelFormat;
		Set->OutFormat = Out.pixelFormat;
		UE_LOG(LogApex, Display, TEXT("ApexUpscaler: MetalFX %s, %dx%d (textures) -> %dx%d, formats %d/%d/%d, tracked %d%d%d, usage colour 0x%x depth 0x%x output 0x%x (needs 0x%x 0x%x 0x%x)"),
			Set->Scaler ? (bUsage ? TEXT("ready") : TEXT("REFUSED (texture usage)")) : TEXT("FAILED"), In.X, In.Y, OutSize.X, OutSize.Y, int32(Color.pixelFormat), int32(Depth.pixelFormat), int32(Out.pixelFormat),
			int32(Color.hazardTrackingMode), int32(Depth.hazardTrackingMode), int32(Out.hazardTrackingMode), uint32(Color.usage), uint32(Depth.usage), uint32(Out.usage),
			Set->Scaler ? uint32(Set->Scaler.colorTextureUsage) : 0u, Set->Scaler ? uint32(Set->Scaler.depthTextureUsage) : 0u, Set->Scaler ? uint32(Set->Scaler.outputTextureUsage) : 0u);
		return bUsage && Set->Motion && Set->NearDepth && Set->Edges ? Set : nullptr;
	}

	/** Everything one frame's command buffer needs, by value; the four engine textures are retained by the caller. */
	struct FMetalFXFrame
	{
		id<MTLTexture> Color = nil;
		id<MTLTexture> Depth = nil;
		id<MTLTexture> Velocity = nil;
		id<MTLTexture> Out = nil;
		TRefCountPtr<FMetalFXHistory> History;
		FMotionParams Motion;
		FVector2f Jitter = FVector2f::ZeroVector;
		FIntPoint InSize = FIntPoint(0, 0);
		bool bReset = false;
		bool bEdges = false;
		bool bForceFail = false;
	};

	void Fail(const TCHAR* Why)
	{
		if (!GFailed.exchange(true))
		{
			UE_LOG(LogApex, Warning, TEXT("ApexUpscaler: %s; MetalFX is off for this session, back to TSR"), Why);
		}
	}

	/** Encodes and commits MetalFX's own command buffer. Runs inside RHIRunOnQueue, after everything submitted before it. */
	void EncodeFrame(id<MTLCommandQueue> Q, const FMetalFXFrame& F)
	{
		const FKernels& K = Kernels(Q.device);
		id<MTLComputePipelineState> Kernel = K.Motion;
		FMetalFXHistory& H = *F.History;
		if (!H.Set.IsValid() || !H.Set->Matches(F.Color, F.Depth, F.Out))
		{
			// A camera cut starts a new history: take over the last scaler (and reset it) instead of making another one.
			// Never destroyed: a static destructor would release MetalFX after exit() began, MetalFX's own statics are gone
			// by then ("mutex lock failed"), and the game hangs in the crash handler instead of closing.
			static TRefCountPtr<FScalerSet>& Last = *new TRefCountPtr<FScalerSet>();
			if (!Last.IsValid() || !Last->Matches(F.Color, F.Depth, F.Out))
			{
				Last = nullptr;
				Last = CreateSet(Q.device, F.Color, F.Depth, F.Out);
			}
			H.Set = Last;
		}
		if (!Kernel || !H.Set.IsValid())
		{
			Fail(TEXT("no scaler for these textures"));
			return;
		}
		const TRefCountPtr<FScalerSet> Set = H.Set;
		if (F.InSize.X > Set->InExtent.X || F.InSize.Y > Set->InExtent.Y || F.InSize.X < 1 || F.InSize.Y < 1
			|| int32(F.Depth.width) < F.InSize.X || int32(F.Depth.height) < F.InSize.Y)
		{
			Fail(*FString::Printf(TEXT("view %dx%d does not fit its textures (colour %dx%d, depth %dx%d)"), F.InSize.X, F.InSize.Y,
				Set->InExtent.X, Set->InExtent.Y, int32(F.Depth.width), int32(F.Depth.height)));
			return;
		}
		if (int32(F.Velocity.width) < F.InSize.X || int32(F.Velocity.height) < F.InSize.Y)
		{
			static std::atomic<int32> Told{ 0 };
			if (Told++ < 3)
			{
				UE_LOG(LogApex, Display, TEXT("ApexUpscaler: velocity is a %dx%d stand-in for a %dx%d view, camera motion only"), int32(F.Velocity.width), int32(F.Velocity.height), F.InSize.X, F.InSize.Y);
			}
		}

		id<MTLCommandBuffer> Cmd = [Q commandBuffer];   // retains what is encoded into it (the engine's own buffers do not)
		Cmd.label = @"ApexMetalFX";
		id<MTLComputeCommandEncoder> Enc = [Cmd computeCommandEncoder];
		Enc.label = @"ApexMetalFX.Motion";
		[Enc setComputePipelineState:Kernel];
		[Enc setTexture:F.Velocity atIndex:0];
		[Enc setTexture:F.Depth atIndex:1];
		[Enc setTexture:Set->Motion atIndex:2];
		[Enc setTexture:Set->NearDepth atIndex:3];
		[Enc setBytes:&F.Motion length:sizeof(F.Motion) atIndex:0];
		[Enc dispatchThreads:MTLSizeMake(F.InSize.X, F.InSize.Y, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
		const bool bEdges = F.bEdges && K.Edges;
		if (bEdges)
		{
			if (F.bReset)
			{
				FMotionParams Cut = F.Motion;
				Cut.Opt[0] = 2.f;
				[Enc setBytes:&Cut length:sizeof(Cut) atIndex:0];
			}
			[Enc setComputePipelineState:K.Edges];   // same encoder: Metal orders the two dispatches by the motion texture
			[Enc setTexture:F.Color atIndex:0];
			[Enc setTexture:Set->Motion atIndex:1];
			[Enc setTexture:Set->Edges atIndex:2];
			[Enc dispatchThreads:MTLSizeMake(F.InSize.X, F.InSize.Y, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
		}
		[Enc endEncoding];

		id<MTLFXTemporalScaler> S = Set->Scaler;
		S.colorTexture = bEdges ? Set->Edges : F.Color;
		S.depthTexture = Set->NearDepth;
		S.motionTexture = Set->Motion;
		S.outputTexture = F.Out;
		S.inputContentWidth = F.InSize.X;
		S.inputContentHeight = F.InSize.Y;
		S.jitterOffsetX = F.Jitter.X;
		S.jitterOffsetY = F.Jitter.Y;
		S.motionVectorScaleX = 1.f;
		S.motionVectorScaleY = 1.f;
		S.depthReversed = YES;
		S.reset = (F.bReset || Set->User != &H) ? YES : NO;
		Set->User = &H;
		[S encodeToCommandBuffer:Cmd];
		// The scaler keeps no references to the engine's textures between frames: they may be freed by a resize.
		S.colorTexture = nil;
		S.depthTexture = nil;
		S.motionTexture = nil;
		S.outputTexture = nil;

		if (F.Motion.Opt[1] > 0.f && K.Debug)
		{
			if (!Set->LastColor)
			{
				MTLTextureDescriptor* LastDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:F.Color.pixelFormat width:F.Color.width height:F.Color.height mipmapped:NO];
				LastDesc.storageMode = MTLStorageModePrivate;
				LastDesc.usage = MTLTextureUsageShaderRead;
				Set->LastColor = [Q.device newTextureWithDescriptor:LastDesc];
			}
			id<MTLComputeCommandEncoder> Dbg = [Cmd computeCommandEncoder];
			[Dbg setComputePipelineState:K.Debug];
			[Dbg setTexture:F.Color atIndex:0];
			[Dbg setTexture:Set->LastColor atIndex:1];
			[Dbg setTexture:Set->Motion atIndex:2];
			[Dbg setTexture:F.Out atIndex:3];
			[Dbg setBytes:&F.Motion length:sizeof(F.Motion) atIndex:0];
			[Dbg dispatchThreads:MTLSizeMake(Set->OutSize.X, Set->OutSize.Y, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
			[Dbg endEncoding];
			id<MTLBlitCommandEncoder> Blit = [Cmd blitCommandEncoder];
			[Blit copyFromTexture:F.Color toTexture:Set->LastColor];
			[Blit endEncoding];
			static int32 Frames = 0, Resets = 0;
			Resets += S.reset ? 1 : 0;
			if (++Frames % 60 == 0)
			{
				UE_LOG(LogApex, Display, TEXT("ApexUpscaler: %d debug frames, %d of them started a new history"), Frames, Resets);
			}
		}

		const bool bForceFail = F.bForceFail;
		[Cmd addCompletedHandler:^(id<MTLCommandBuffer> Done)
		{
			GGpuMs = float((Done.GPUEndTime - Done.GPUStartTime) * 1000.0);
			if (Done.error || bForceFail)
			{
				Fail(*FString::Printf(TEXT("MetalFX command buffer failed (%s)"), Done.error ? *FString([Done.error localizedDescription]) : TEXT("forced by apex.Video.MetalFX.ForceFail")));
			}
			(void)Set.GetReference();   // captured: the scaler and its motion texture live until the GPU is done with them
		}];
		[Cmd commit];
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
			History->OutSize = OutSize;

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
			const FVector2f JitterStep = bReset ? FVector2f::ZeroVector : FVector2f(Inputs.TemporalJitterPixels) - History->PrevJitter;
			History->PrevJitter = FVector2f(Inputs.TemporalJitterPixels);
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
			Motion.Opt[0] = CVarDilate.GetValueOnRenderThread() != 0 ? 1.f : 0.f;
			Motion.Opt[1] = float(CVarDebugView.GetValueOnRenderThread());
			Motion.Opt[2] = -JitterStep.X;
			Motion.Opt[3] = -JitterStep.Y;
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
				FMetalFXFrame Frame;
				Frame.Color = (id<MTLTexture>)Pass->Color->GetRHI()->GetNativeResource();
				Frame.Depth = (id<MTLTexture>)Pass->Depth->GetRHI()->GetNativeResource();
				Frame.Velocity = (id<MTLTexture>)Pass->Velocity->GetRHI()->GetNativeResource();
				Frame.Out = (id<MTLTexture>)Pass->Output->GetRHI()->GetNativeResource();
				if (!Frame.Color || !Frame.Depth || !Frame.Velocity || !Frame.Out)
				{
					Fail(TEXT("a scene texture has no Metal texture"));
					return;
				}
				Frame.History = History;
				Frame.Motion = Motion;
				Frame.Jitter = Jitter;
				Frame.InSize = InSize;
				Frame.bReset = bReset;
				Frame.bEdges = CVarEdgeAA.GetValueOnRenderThread() != 0;
				Frame.bForceFail = CVarForceFail.GetValueOnRenderThread() != 0;
				[Frame.Color retain]; [Frame.Depth retain]; [Frame.Velocity retain]; [Frame.Out retain];

				// Order on the queue: the frame's work so far, then MetalFX's own command buffer, then the rest of the frame.
				// RHIRunOnQueue submits the moment it is called, from whatever thread, so everything recorded before it has to
				// have reached the queue by then.
				auto Submit = [Frame]()
				{
					GetIMetalDynamicRHI()->RHIRunOnQueue([Frame](MTL::CommandQueue* Queue)
					{
						@autoreleasepool
						{
							EncodeFrame((id<MTLCommandQueue>)Queue, Frame);
							[Frame.Color release]; [Frame.Depth release]; [Frame.Velocity release]; [Frame.Out release];
						}
					}, /*bWaitForSubmission=*/false);
				};
				if (CVarAsyncSubmit.GetValueOnRenderThread() != 0)
				{
					// Send the work so far on its way and make the next batch of commands wait (on the RHI side, not here) until
					// that submission has completed; the first thing in that batch is ours.
					RHICmdList.ImmediateFlush(EImmediateFlushType::DispatchToRHIThread, ERHISubmitFlags::SubmitToGPU);
					if (const FGraphEventRef Submitted = GRHICommandList.GetCompletionEvent())
					{
						GRHICommandList.AddNextDispatchPrerequisite(Submitted);
					}
					RHICmdList.EnqueueLambda(TEXT("ApexMetalFX"), [Submit](FRHICommandListBase&) { Submit(); });
				}
				else
				{
					RHICmdList.ImmediateFlush(EImmediateFlushType::FlushRHIThread, ERHISubmitFlags::SubmitToGPU);
					Submit();
				}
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
