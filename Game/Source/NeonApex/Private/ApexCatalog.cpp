#include "ApexCatalog.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/StaticMesh.h"

#define LOCTEXT_NAMESPACE "ApexCatalog"

namespace
{
	FApexCarSpec MakeCar(FName Id, FText Name, FText Tag, EApexCarClass Class, EApexBodyStyle Style,
		float Top, float Accel, float Handling, float Nitro, float Mass, FVector Extent, float WheelR,
		FLinearColor Paint, FLinearColor Glow, int32 Price)
	{
		FApexCarSpec C;
		C.Id = Id; C.DisplayName = Name; C.Tagline = Tag; C.Class = Class; C.BodyStyle = Style;
		C.TopSpeedKmh = Top; C.Accel0To100 = Accel; C.Handling = Handling; C.Nitro = Nitro; C.MassKg = Mass;
		C.BodyExtent = Extent; C.WheelRadius = WheelR; C.DefaultPaint = Paint; C.AccentGlow = Glow; C.Price = Price;
		return C;
	}
}

const TArray<FApexCarSpec>& ApexCatalog::GetCars()
{
	static const TArray<FApexCarSpec> Cars = {
		MakeCar("sparrow", LOCTEXT("Sparrow", "SPARROW LX"), LOCTEXT("SparrowTag", "Tiny, twitchy, fearless."),
			EApexCarClass::D, EApexBodyStyle::Hatch, 245.f, 3.9f, 0.85f, 0.55f, 1050.f, FVector(390, 185, 135), 33.f,
			FLinearColor(1.0f, 0.75f, 0.05f), FLinearColor(1.0f, 0.2f, 0.9f), 0),
		MakeCar("bulldog", LOCTEXT("Bulldog", "BULLDOG V8"), LOCTEXT("BulldogTag", "Bullies traffic for breakfast."),
			EApexCarClass::C, EApexBodyStyle::Muscle, 270.f, 3.6f, 0.45f, 0.6f, 1750.f, FVector(490, 205, 130), 38.f,
			FLinearColor(0.05f, 0.15f, 0.9f), FLinearColor(1.0f, 0.45f, 0.0f), 0),
		MakeCar("kestrel", LOCTEXT("Kestrel", "KESTREL GT"), LOCTEXT("KestrelTag", "Balanced. Sharp. Hungry."),
			EApexCarClass::B, EApexBodyStyle::Wedge, 300.f, 3.1f, 0.65f, 0.65f, 1380.f, FVector(455, 198, 112), 36.f,
			FLinearColor(0.9f, 0.05f, 0.12f), FLinearColor(0.0f, 0.95f, 1.0f), 8000),
		MakeCar("hexrunner", LOCTEXT("Hex", "HEX RUNNER"), LOCTEXT("HexTag", "Drift machine with a short fuse."),
			EApexCarClass::B, EApexBodyStyle::Hatch, 290.f, 3.0f, 0.9f, 0.6f, 1150.f, FVector(410, 192, 128), 34.f,
			FLinearColor(0.1f, 0.95f, 0.35f), FLinearColor(0.6f, 0.1f, 1.0f), 9500),
		MakeCar("vanta", LOCTEXT("Vanta", "VANTA SPECTRE"), LOCTEXT("VantaTag", "Black paint, white knuckles."),
			EApexCarClass::A, EApexBodyStyle::Wedge, 330.f, 2.7f, 0.7f, 0.75f, 1420.f, FVector(470, 200, 108), 37.f,
			FLinearColor(0.02f, 0.02f, 0.03f), FLinearColor(1.0f, 0.05f, 0.25f), 18000),
		MakeCar("ironclad", LOCTEXT("Ironclad", "IRONCLAD TEMPEST"), LOCTEXT("IroncladTag", "A battering ram with a turbo."),
			EApexCarClass::A, EApexBodyStyle::Muscle, 320.f, 2.9f, 0.5f, 0.8f, 1900.f, FVector(500, 210, 128), 39.f,
			FLinearColor(0.55f, 0.57f, 0.6f), FLinearColor(1.0f, 0.85f, 0.0f), 22000),
		MakeCar("novazero", LOCTEXT("Nova", "NOVA ZERO"), LOCTEXT("NovaTag", "Built for one thing: the horizon."),
			EApexCarClass::S, EApexBodyStyle::Prototype, 365.f, 2.3f, 0.8f, 0.85f, 1250.f, FVector(480, 205, 100), 36.f,
			FLinearColor(1.0f, 1.0f, 1.0f), FLinearColor(0.0f, 1.0f, 0.6f), 40000),
		MakeCar("phantomx", LOCTEXT("Phantom", "PHANTOM APEX-X"), LOCTEXT("PhantomTag", "The final boss of the garage."),
			EApexCarClass::S, EApexBodyStyle::Wedge, 385.f, 2.1f, 0.75f, 1.0f, 1350.f, FVector(475, 204, 104), 37.f,
			FLinearColor(0.45f, 0.0f, 0.95f), FLinearColor(1.0f, 0.3f, 0.0f), 60000),
	};
	return Cars;
}

const FApexCarSpec& ApexCatalog::GetCar(int32 Index)
{
	const TArray<FApexCarSpec>& Cars = GetCars();
	return Cars[FMath::Clamp(Index, 0, Cars.Num() - 1)];
}

int32 ApexCatalog::FindCarIndex(FName Id)
{
	return GetCars().IndexOfByPredicate([Id](const FApexCarSpec& C) { return C.Id == Id; });
}

const TArray<FApexTrackInfo>& ApexCatalog::GetTracks()
{
	static const TArray<FApexTrackInfo> Tracks = []
	{
		TArray<FApexTrackInfo> T;
		FApexTrackInfo Harbor;
		Harbor.Id = "neon_harbor";
		Harbor.DisplayName = LOCTEXT("Harbor", "NEON HARBOR");
		Harbor.Description = LOCTEXT("HarborDesc", "Night circuit through a glowing port city. Banked sweepers, a container-yard shortcut and a harbor jump that clears the water.");
		Harbor.DefaultLaps = 3;
		Harbor.ThemeColor = FLinearColor(0.0f, 0.9f, 1.0f);
		T.Add(Harbor);

		FApexTrackInfo Canyon;
		Canyon.Id = "solar_canyon";
		Canyon.DisplayName = LOCTEXT("Canyon", "SOLAR CANYON");
		Canyon.Description = LOCTEXT("CanyonDesc", "Sunset desert run. Huge mesa jumps, twisted barrel-roll ramps and a cliffside shortcut.");
		Canyon.DefaultLaps = 2;
		Canyon.ThemeColor = FLinearColor(1.0f, 0.45f, 0.05f);
		T.Add(Canyon);
		return T;
	}();
	return Tracks;
}

const FApexTrackInfo& ApexCatalog::GetTrack(FName Id)
{
	const TArray<FApexTrackInfo>& Tracks = GetTracks();
	const FApexTrackInfo* Found = Tracks.FindByPredicate([Id](const FApexTrackInfo& T) { return T.Id == Id; });
	return Found ? *Found : Tracks[0];
}

const TArray<FText>& ApexCatalog::GetRivalNames()
{
	static const TArray<FText> Names = {
		LOCTEXT("R1", "VOLT"), LOCTEXT("R2", "KAIJU"), LOCTEXT("R3", "MIRAGE"), LOCTEXT("R4", "RAZORBACK"),
		LOCTEXT("R5", "STATIC"), LOCTEXT("R6", "NIGHTJAR"), LOCTEXT("R7", "CINDER"), LOCTEXT("R8", "HALCYON"),
	};
	return Names;
}

const TArray<FLinearColor>& ApexCatalog::GetPaintSwatches()
{
	static const TArray<FLinearColor> Swatches = {
		FLinearColor(0.9f, 0.05f, 0.12f), FLinearColor(1.0f, 0.45f, 0.0f), FLinearColor(1.0f, 0.8f, 0.05f),
		FLinearColor(0.1f, 0.95f, 0.35f), FLinearColor(0.0f, 0.8f, 1.0f), FLinearColor(0.05f, 0.15f, 0.9f),
		FLinearColor(0.45f, 0.0f, 0.95f), FLinearColor(1.0f, 0.1f, 0.6f), FLinearColor(1.0f, 1.0f, 1.0f),
		FLinearColor(0.55f, 0.57f, 0.6f), FLinearColor(0.02f, 0.02f, 0.03f),
	};
	return Swatches;
}

// ---------------------------------------------------------------------------------------------

UMaterialInterface* ApexAssets::LoadMaterial(const TCHAR* Path)
{
	if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, Path, nullptr, LOAD_NoWarn | LOAD_Quiet))
	{
		return M;
	}
	return LoadObject<UMaterialInterface>(nullptr, ApexConst::FallbackMaterial);
}

UStaticMesh* ApexAssets::LoadMesh(const TCHAR* Path)
{
	return LoadObject<UStaticMesh>(nullptr, Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
}

bool ApexAssets::HasAuthoredMaterial(const TCHAR* Path)
{
	return LoadObject<UMaterialInterface>(nullptr, Path, nullptr, LOAD_NoWarn | LOAD_Quiet) != nullptr;
}

UMaterialInstanceDynamic* ApexAssets::MakePaint(UObject* Outer, const FLinearColor& Color, float Metallic, float Roughness)
{
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(LoadMaterial(ApexConst::PaintMaterial), Outer);
	if (MID)
	{
		MID->SetVectorParameterValue(ApexConst::ParamColor, Color);
		MID->SetScalarParameterValue(ApexConst::ParamMetallic, Metallic);
		MID->SetScalarParameterValue(ApexConst::ParamRoughness, Roughness);
		// M_Apex_Paint defaults to a mirror clear coat (ClearCoat 1, coat roughness 0.04), which suits car paint but turns
		// rough surfaces (walls, tyres, rock, concrete) into mirrors that smear every neon line across them. Fade the
		// coat out for rough inputs and soften it with the base roughness.
		const float Coat = 1.f - FMath::SmoothStep(0.25f, 0.45f, Roughness);
		MID->SetScalarParameterValue(TEXT("ClearCoat"), Coat);
		MID->SetScalarParameterValue(TEXT("ClearCoatRoughness"), FMath::Lerp(0.04f, 0.3f, FMath::Clamp(Roughness, 0.f, 1.f)));
	}
	return MID;
}

UMaterialInstanceDynamic* ApexAssets::MakeGlow(UObject* Outer, const FLinearColor& Color, float Strength)
{
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(LoadMaterial(ApexConst::EmissiveMaterial), Outer);
	if (MID)
	{
		MID->SetVectorParameterValue(ApexConst::ParamColor, Color);
		MID->SetScalarParameterValue(ApexConst::ParamEmissive, Strength);
	}
	return MID;
}

#undef LOCTEXT_NAMESPACE
