#include "ApexCatalog.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/StaticMesh.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#define LOCTEXT_NAMESPACE "ApexCatalog"

// ---------------------------------------------------------------------------------------------
// Car imports: the "cars" section of Content/NeonApex/Data/imported_assets.json (apex_import_assets.py).
// Parsed once; every key is optional so a partial or older file degrades to the placeholder body.
// ---------------------------------------------------------------------------------------------
namespace ApexCarImportParse
{
	using FObj = TSharedPtr<FJsonObject>;

	FObj GetObj(const FObj& O, const TCHAR* Key)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return (O && O->TryGetObjectField(Key, Out) && Out) ? *Out : FObj();
	}

	const TArray<TSharedPtr<FJsonValue>>* GetArr(const FObj& O, const TCHAR* Key)
	{
		const TArray<TSharedPtr<FJsonValue>>* Out = nullptr;
		return (O && O->TryGetArrayField(Key, Out)) ? Out : nullptr;
	}

	float GetNum(const FObj& O, const TCHAR* Key, float Default)
	{
		double V = 0.0;
		return (O && O->TryGetNumberField(Key, V)) ? (float)V : Default;
	}

	FString GetStr(const FObj& O, const TCHAR* Key)
	{
		FString V;
		return (O && O->TryGetStringField(Key, V)) ? V : FString();
	}

	bool ValueToVec(const TSharedPtr<FJsonValue>& V, FVector& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (!V.IsValid() || !V->TryGetArray(A) || !A || A->Num() < 3)
		{
			return false;
		}
		Out = FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
		return true;
	}

	bool GetVec(const FObj& O, const TCHAR* Key, FVector& Out)
	{
		return O && ValueToVec(O->TryGetField(Key), Out);
	}

	void GetVecList(const FObj& O, const TCHAR* Key, TArray<FVector>& Out)
	{
		if (const TArray<TSharedPtr<FJsonValue>>* A = GetArr(O, Key))
		{
			for (const TSharedPtr<FJsonValue>& V : *A)
			{
				FVector P;
				if (ValueToVec(V, P))
				{
					Out.Add(P);
				}
			}
		}
	}

	/** "#RRGGBB" (sRGB) -> linear colour. */
	bool HexToLinear(const FString& Hex, FLinearColor& Out)
	{
		if (Hex.Len() < 6)
		{
			return false;
		}
		Out = FLinearColor(FColor::FromHex(Hex));
		return true;
	}

	FLinearColor GetHex(const FObj& O, const TCHAR* Key, const FLinearColor& Default)
	{
		FLinearColor C = Default;
		HexToLinear(GetStr(O, Key), C);
		return C;
	}

	/** "/Game/A/B/SM_Body.SM_Body" + "SM_Caliper" -> "/Game/A/B/SM_Caliper.SM_Caliper". */
	FString SiblingObjectPath(const FString& RefObjectPath, const FString& AssetName)
	{
		if (AssetName.IsEmpty())
		{
			return FString();
		}
		if (AssetName.StartsWith(TEXT("/")))
		{
			return AssetName.Contains(TEXT(".")) ? AssetName : AssetName + TEXT(".") + FPaths::GetBaseFilename(AssetName);
		}
		int32 Slash = INDEX_NONE;
		if (!RefObjectPath.FindLastChar(TEXT('/'), Slash))
		{
			return FString();
		}
		return RefObjectPath.Left(Slash + 1) + AssetName + TEXT(".") + AssetName;
	}

	bool ParseCar(FName Id, const FObj& Entry, FApexCarImport& Car)
	{
		Car.Id = Id;
		Car.BodyMesh = GetStr(Entry, TEXT("body"));
		if (Car.BodyMesh.IsEmpty())
		{
			return false; // nothing to show: keep the placeholder
		}
		const FObj CJ = GetObj(Entry, TEXT("car_json"));
		Car.DisplayName = GetStr(CJ, TEXT("display_name"));
		Car.AssetName = GetStr(CJ, TEXT("name"));

		// ---- dims / bounds
		const FObj Dims = GetObj(CJ, TEXT("dims_cm"));
		Car.Length = GetNum(Dims, TEXT("length"), Car.Length);
		Car.Width = GetNum(Dims, TEXT("width_body_no_mirrors"), GetNum(Dims, TEXT("width"), Car.Width));
		Car.Height = GetNum(Dims, TEXT("height"), Car.Height);
		const FObj Bounds = GetObj(CJ, TEXT("bounds_cm"));
		if (!GetVec(Bounds, TEXT("min"), Car.BoundsMin) || !GetVec(Bounds, TEXT("max"), Car.BoundsMax))
		{
			Car.BoundsMin = FVector(-Car.Length * 0.5f, -Car.Width * 0.5f, 0.f);
			Car.BoundsMax = FVector(Car.Length * 0.5f, Car.Width * 0.5f, Car.Height);
		}
		Car.MassKg = GetNum(CJ, TEXT("mass_kg"), 0.f);
		const FObj Clear = GetObj(CJ, TEXT("ground_clearance_cm"));
		Car.GroundClearance = GetNum(Clear, TEXT("floor_shell_min_z"), GetNum(Clear, TEXT("body_min_z"), Car.GroundClearance));
		const FObj Susp = GetObj(CJ, TEXT("suspension"));
		Car.MaxRaiseCm = FMath::Max(GetNum(Susp, TEXT("max_raise_cm"), Car.MaxRaiseCm), 0.5f);
		Car.MaxDropCm = FMath::Max(GetNum(Susp, TEXT("max_drop_cm"), Car.MaxDropCm), 0.5f);

		// ---- wheels
		static const TCHAR* WheelKeys[4] = { TEXT("wheel_fl"), TEXT("wheel_fr"), TEXT("wheel_rl"), TEXT("wheel_rr") };
		static const TCHAR* CaliperKeys[4] = { TEXT("caliper_fl"), TEXT("caliper_fr"), TEXT("caliper_rl"), TEXT("caliper_rr") };
		const FObj WheelBones = GetObj(CJ, TEXT("wheel_bones"));
		const FObj Bones = GetObj(CJ, TEXT("bones"));
		const FObj RadiusObj = GetObj(CJ, TEXT("wheel_radius_cm"));
		const FObj WidthObj = GetObj(CJ, TEXT("wheel_width_cm"));
		const FObj TrackObj = GetObj(CJ, TEXT("track_width_cm"));
		const float Wheelbase = GetNum(CJ, TEXT("wheelbase_cm"), Car.Length * 0.6f);
		for (int32 i = 0; i < 4; ++i)
		{
			const bool bFront = i < 2;
			const bool bLeft = (i % 2) == 0;
			const TCHAR* Axle = bFront ? TEXT("front") : TEXT("rear");
			const float R = GetNum(RadiusObj, Axle, 35.f);
			Car.WheelRadius[i] = FMath::Clamp(R, 15.f, 70.f);
			Car.WheelWidth[i] = GetNum(WidthObj, Axle, 26.f);
			if (!GetVec(WheelBones, WheelKeys[i], Car.Hub[i]) && !GetVec(Bones, WheelKeys[i], Car.Hub[i]))
			{
				const float HalfTrack = GetNum(TrackObj, Axle, Car.Width * 0.82f) * 0.5f;
				Car.Hub[i] = FVector(bFront ? Wheelbase * 0.5f : -Wheelbase * 0.5f, bLeft ? -HalfTrack : HalfTrack, Car.WheelRadius[i]);
			}
		}
		// Camber (Hexrunner): the SM_ wheel / caliper meshes are upright; roll each one about its hub so its axle
		// lies on car.json wheel_axles (outward unit vectors), or on camber_deg (negative = top of the tyre inboard).
		const FObj Axles = GetObj(CJ, TEXT("wheel_axles"));
		const FObj Camber = GetObj(CJ, TEXT("camber_deg"));
		for (int32 i = 0; i < 4; ++i)
		{
			const bool bLeft = (i % 2) == 0;
			const FVector Plain(0.f, bLeft ? -1.f : 1.f, 0.f);
			FVector Axle;
			if (!GetVec(Axles, WheelKeys[i], Axle) || Axle.IsNearlyZero())
			{
				const float Deg = GetNum(Camber, i < 2 ? TEXT("front") : TEXT("rear"), 0.f);
				if (FMath::IsNearlyZero(Deg, 0.01f))
				{
					continue;
				}
				// Negative camber tips the outward axle up: (0, +-cos, -sin(deg)).
				const float Rad = FMath::DegreesToRadians(FMath::Clamp(Deg, -15.f, 15.f));
				Axle = FVector(0.f, Plain.Y * FMath::Cos(Rad), -FMath::Sin(Rad));
			}
			Axle.Normalize();
			if (Axle.Y * Plain.Y > 0.9f)
			{
				Car.WheelCamber[i] = FQuat::FindBetweenNormals(Plain, Axle);
			}
		}
		// Wheel meshes: left as given, right = "_r" key or the mirrored left mesh; rear falls back to front.
		const FString FrontL = GetStr(Entry, TEXT("wheel_front"));
		const FString FrontR = GetStr(Entry, TEXT("wheel_front_r"));
		const FString RearL = GetStr(Entry, TEXT("wheel_rear"));
		const FString RearR = GetStr(Entry, TEXT("wheel_rear_r"));
		Car.WheelMesh[0] = FrontL;
		Car.WheelMesh[1] = FrontR.IsEmpty() ? FrontL : FrontR;
		Car.bWheelMirrored[1] = FrontR.IsEmpty();
		Car.WheelMesh[2] = RearL.IsEmpty() ? FrontL : RearL;
		const bool bRearRMissing = RearR.IsEmpty();
		Car.WheelMesh[3] = bRearRMissing ? (RearL.IsEmpty() ? Car.WheelMesh[1] : RearL) : RearR;
		Car.bWheelMirrored[3] = bRearRMissing && (!RearL.IsEmpty() || Car.bWheelMirrored[1]);

		// Calipers: the entry may carry full paths ("calipers": {"caliper_fl": "/Game/..."}); otherwise car_json names
		// a mesh that was imported next to the body.
		const FObj CaliperPaths = GetObj(Entry, TEXT("calipers"));
		const FObj Calipers = GetObj(CJ, TEXT("calipers"));
		for (int32 i = 0; i < 4; ++i)
		{
			const FObj C = GetObj(Calipers, CaliperKeys[i]);
			Car.CaliperPos[i] = Car.Hub[i];
			if (!C && !CaliperPaths)
			{
				continue;
			}
			GetVec(C, TEXT("pos"), Car.CaliperPos[i]);
			Car.CaliperAngleDeg[i] = GetNum(C, TEXT("angle_deg"), 0.f);
			FString Path = GetStr(CaliperPaths, CaliperKeys[i]);
			if (Path.IsEmpty())
			{
				Path = SiblingObjectPath(Car.BodyMesh, GetStr(C, TEXT("mesh")));
			}
			Car.CaliperMesh[i] = Path;
		}

		// ---- exhausts (fall back to the exhaust bones: exhaust_bones {name: {pos, dir}})
		if (const TArray<TSharedPtr<FJsonValue>>* Ex = GetArr(CJ, TEXT("exhausts")))
		{
			for (const TSharedPtr<FJsonValue>& V : *Ex)
			{
				const FObj E = V.IsValid() ? V->AsObject() : FObj();
				FApexCarExhaust X;
				if (!GetVec(E, TEXT("pos"), X.Pos))
				{
					continue;
				}
				FVector Dir;
				if (GetVec(E, TEXT("dir"), Dir) && !Dir.IsNearlyZero())
				{
					X.Dir = Dir.GetSafeNormal();
				}
				X.RadiusCm = FMath::Clamp(GetNum(E, TEXT("radius_cm"), 4.f), 1.f, 20.f);
				Car.Exhausts.Add(X);
			}
		}
		if (Car.Exhausts.Num() == 0)
		{
			if (const FObj EB = GetObj(CJ, TEXT("exhaust_bones")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : EB->Values)
				{
					const FObj E = Pair.Value.IsValid() ? Pair.Value->AsObject() : FObj();
					FApexCarExhaust X;
					if (GetVec(E, TEXT("pos"), X.Pos))
					{
						FVector Dir;
						if (GetVec(E, TEXT("dir"), Dir) && !Dir.IsNearlyZero())
						{
							X.Dir = Dir.GetSafeNormal();
						}
						Car.Exhausts.Add(X);
					}
				}
			}
		}

		// ---- lights
		GetVecList(CJ, TEXT("headlights"), Car.Headlights);
		GetVecList(CJ, TEXT("taillights"), Car.Taillights);
		GetVecList(CJ, TEXT("brakelights"), Car.Brakelights);
		if (const FObj Aux = GetObj(CJ, TEXT("aux_lights")))
		{
			GetVecList(Aux, TEXT("positions"), Car.AuxLights);
			FVector Dir;
			if (GetVec(Aux, TEXT("dir"), Dir) && !Dir.IsNearlyZero())
			{
				Car.AuxLightDir = Dir.GetSafeNormal();
			}
			Car.AuxLightRadiusCm = FMath::Clamp(GetNum(Aux, TEXT("radius_cm"), Car.AuxLightRadiusCm), 1.f, 30.f);
		}

		// ---- paint
		const FObj PaintSetup = GetObj(CJ, TEXT("paint_setup"));
		Car.FlakeIntensity = GetNum(PaintSetup, TEXT("flake_intensity"), Car.FlakeIntensity);
		Car.ClearCoatRoughness = GetNum(PaintSetup, TEXT("clearcoat_roughness"), Car.ClearCoatRoughness);
		const FString DefaultName = GetStr(CJ, TEXT("default_variant"));
		if (const TArray<TSharedPtr<FJsonValue>>* PV = GetArr(CJ, TEXT("paint_variants")))
		{
			for (const TSharedPtr<FJsonValue>& V : *PV)
			{
				const FObj P = V.IsValid() ? V->AsObject() : FObj();
				FApexCarPaintVariant Var;
				if (!P || !HexToLinear(GetStr(P, TEXT("base_hex")), Var.Base))
				{
					continue;
				}
				Var.Name = GetStr(P, TEXT("name"));
				Var.Accent = GetHex(P, TEXT("accent_hex"), Var.Accent);
				Var.Underglow = GetHex(P, TEXT("underglow_hex"), Var.Accent);
				Var.bHasLivery = HexToLinear(GetStr(P, TEXT("livery_hex")), Var.Livery);
				Var.Metallic = GetNum(P, TEXT("metallic"), Var.Metallic);
				Var.Roughness = GetNum(P, TEXT("roughness"), Var.Roughness);
				Var.Coat = GetNum(P, TEXT("coat"), Var.Coat);
				if (!DefaultName.IsEmpty() && Var.Name == DefaultName)
				{
					Car.DefaultPaint = Car.Paints.Num();
				}
				Car.Paints.Add(Var);
			}
		}
		if (Car.Paints.Num() == 0 && PaintSetup)
		{
			FApexCarPaintVariant Var;
			if (HexToLinear(GetStr(PaintSetup, TEXT("base_hex")), Var.Base))
			{
				Var.Name = TEXT("Default");
				Var.Metallic = GetNum(PaintSetup, TEXT("metallic"), Var.Metallic);
				Var.Roughness = GetNum(PaintSetup, TEXT("roughness"), Var.Roughness);
				Car.Paints.Add(Var);
			}
		}

		// ---- per-slot PBR values
		if (const FObj Mats = GetObj(CJ, TEXT("materials")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Mats->Values)
			{
				const FObj M = Pair.Value.IsValid() ? Pair.Value->AsObject() : FObj();
				if (!M)
				{
					continue;
				}
				FApexCarMaterialDef Def;
				Def.Color = GetHex(M, TEXT("color"), Def.Color);
				Def.Metallic = GetNum(M, TEXT("metallic"), Def.Metallic);
				Def.Roughness = GetNum(M, TEXT("roughness"), Def.Roughness);
				Def.Alpha = GetNum(M, TEXT("alpha"), Def.Alpha);
				Def.Coat = GetNum(M, TEXT("coat"), Def.Coat);
				Def.CoatRoughness = GetNum(M, TEXT("coat_roughness"), Def.CoatRoughness);
				Def.bEmissive = HexToLinear(GetStr(M, TEXT("emission")), Def.Emission);
				Def.Strength = GetNum(M, TEXT("strength"), Def.bEmissive ? 1.f : 0.f);
				Def.BrakeStrength = GetNum(M, TEXT("brake_strength"), 0.f);
				FString Slot = Pair.Key;
				Slot.RemoveFromStart(TEXT("M_"));
				Car.Materials.Add(FName(*Slot), Def);
			}
		}

		// ---- plasma nitro (Halcyon X: EV, "nitro exits the plasma thrusters at exhaust_l/_r")
		const FObj Ports = GetObj(CJ, TEXT("nitro_ports"));
		Car.bPlasmaNitro = (Ports && GetStr(Ports, TEXT("style")).Contains(TEXT("plasma")))
			|| GetStr(CJ, TEXT("drivetrain")).Contains(TEXT("plasma"));
		if (Car.bPlasmaNitro)
		{
			FString GlowSlot = GetStr(Ports, TEXT("glow_slot"));
			GlowSlot.RemoveFromStart(TEXT("M_"));
			const FApexCarMaterialDef* Glow = Car.Materials.Find(FName(*(GlowSlot.IsEmpty() ? FString(TEXT("Headlight")) : GlowSlot)));
			if (Glow && Glow->bEmissive)
			{
				Car.PlasmaColor = Glow->Emission;
			}
		}
		return true;
	}

	TMap<FName, FApexCarImport> LoadAll()
	{
		TMap<FName, FApexCarImport> Out;
		const FString Path = FPaths::ProjectContentDir() / TEXT("NeonApex/Data/imported_assets.json");
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			UE_LOG(LogApex, Log, TEXT("Car imports: %s not found; all cars use placeholder bodies."), *Path);
			return Out;
		}
		FObj Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
		{
			UE_LOG(LogApex, Warning, TEXT("Car imports: could not parse %s; all cars use placeholder bodies."), *Path);
			return Out;
		}
		if (const FObj Cars = GetObj(Root, TEXT("cars")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Cars->Values)
			{
				const FObj Entry = Pair.Value.IsValid() ? Pair.Value->AsObject() : FObj();
				FApexCarImport Car;
				const FName Id(*Pair.Key);
				if (Entry && ParseCar(Id, Entry, Car))
				{
					UE_LOG(LogApex, Log, TEXT("Car import '%s': %d exhausts, %d paint variants."), *Pair.Key, Car.Exhausts.Num(), Car.Paints.Num());
					Out.Add(Id, MoveTemp(Car));
				}
			}
		}
		return Out;
	}
}

int32 FApexCarImport::FindPaint(const FLinearColor& Paint) const
{
	int32 Best = INDEX_NONE;
	float BestDist = 0.0025f; // squared linear distance: same swatch, allowing for save-game float noise
	for (int32 i = 0; i < Paints.Num(); ++i)
	{
		const FLinearColor& B = Paints[i].Base;
		const float D = FMath::Square(B.R - Paint.R) + FMath::Square(B.G - Paint.G) + FMath::Square(B.B - Paint.B);
		if (D < BestDist)
		{
			BestDist = D;
			Best = i;
		}
	}
	return Best;
}

const FApexCarImport* ApexCatalog::FindCarImport(FName ImportId)
{
	static const TMap<FName, FApexCarImport> Imports = ApexCarImportParse::LoadAll();
	return ImportId.IsNone() ? nullptr : Imports.Find(ImportId);
}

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
	static const TArray<FApexCarSpec> Cars = []
	{
		// Garage order: class D -> S. Ids are what the save game stores, so they never change; names and classes
		// follow car.json (display_name / class). Handling stats are designer-tuned here, matched to the car.json
		// 1-10 stats (SPD / ACC / HAN / NIT) inside each class band.
		TArray<FApexCarSpec> List = {
		MakeCar("sparrow", LOCTEXT("Sparrow", "SPARROW RS"), LOCTEXT("SparrowTag", "Rally hatch. Tiny, twitchy, fearless."),
			EApexCarClass::D, EApexBodyStyle::Hatch, 245.f, 3.9f, 0.85f, 0.55f, 1050.f, FVector(390, 185, 135), 33.f,
			FLinearColor(1.0f, 0.75f, 0.05f), FLinearColor(1.0f, 0.2f, 0.9f), 0),
		MakeCar("bulldog", LOCTEXT("Bulldog", "BULLDOG V8"), LOCTEXT("BulldogTag", "Bullies traffic for breakfast."),
			EApexCarClass::C, EApexBodyStyle::Muscle, 270.f, 3.6f, 0.45f, 0.6f, 1750.f, FVector(490, 205, 130), 38.f,
			FLinearColor(0.05f, 0.15f, 0.9f), FLinearColor(1.0f, 0.45f, 0.0f), 0),
		MakeCar("kestrel", LOCTEXT("Kestrel", "KESTREL SPYDER"), LOCTEXT("KestrelTag", "Balanced. Sharp. Hungry."),
			EApexCarClass::B, EApexBodyStyle::Wedge, 300.f, 3.1f, 0.8f, 0.62f, 1380.f, FVector(455, 198, 112), 36.f,
			FLinearColor(0.9f, 0.05f, 0.12f), FLinearColor(0.0f, 0.95f, 1.0f), 8000),
		MakeCar("hexrunner", LOCTEXT("Hex", "HEXRUNNER DR"), LOCTEXT("HexTag", "Drift machine with a short fuse."),
			EApexCarClass::B, EApexBodyStyle::Hatch, 290.f, 3.2f, 0.9f, 0.7f, 1150.f, FVector(410, 192, 128), 34.f,
			FLinearColor(0.1f, 0.95f, 0.35f), FLinearColor(0.6f, 0.1f, 1.0f), 9500),
		MakeCar("vanta", LOCTEXT("Vanta", "VANTA"), LOCTEXT("VantaTag", "Violet blur, white knuckles."),
			EApexCarClass::A, EApexBodyStyle::Wedge, 335.f, 2.6f, 0.7f, 0.75f, 1420.f, FVector(470, 200, 108), 37.f,
			FLinearColor(0.02f, 0.02f, 0.03f), FLinearColor(1.0f, 0.05f, 0.25f), 18000),
		// Aurora GT (A; car.json 8 / 7 / 7 / 8): the grand tourer. Between Vanta and Ironclad on pace, a softer and
		// more forgiving chassis than Vanta, and a long nitro bar for the straights.
		MakeCar("aurora", LOCTEXT("Aurora", "AURORA GT"), LOCTEXT("AuroraTag", "Grand tourer with a sunset temper."),
			EApexCarClass::A, EApexBodyStyle::Wedge, 325.f, 2.85f, 0.66f, 0.8f, 1480.f, FVector(471, 194, 122), 35.5f,
			FLinearColor(1.0f, 0.08f, 0.26f), FLinearColor(1.0f, 0.17f, 0.84f), 20000),
		MakeCar("ironclad", LOCTEXT("Ironclad", "IRONCLAD BASTION"), LOCTEXT("IroncladTag", "A battering ram with a turbo."),
			EApexCarClass::A, EApexBodyStyle::Muscle, 320.f, 2.9f, 0.5f, 0.75f, 1900.f, FVector(500, 210, 128), 39.f,
			FLinearColor(0.55f, 0.57f, 0.6f), FLinearColor(1.0f, 0.85f, 0.0f), 22000),
		MakeCar("novazero", LOCTEXT("Nova", "NOVA ZERO"), LOCTEXT("NovaTag", "Built for one thing: the horizon."),
			EApexCarClass::S, EApexBodyStyle::Prototype, 365.f, 2.3f, 0.85f, 0.82f, 1250.f, FVector(480, 205, 100), 36.f,
			FLinearColor(1.0f, 1.0f, 1.0f), FLinearColor(0.0f, 1.0f, 0.6f), 40000),
		// Umbra LT (S; car.json 10 / 9 / 7 / 9): long-tail hypercar. Nova Zero's top speed with a bigger nitro bar,
		// but a lazier front end; the S-class step between Nova Zero and Halcyon X.
		MakeCar("spectre", LOCTEXT("Spectre", "UMBRA LT"), LOCTEXT("SpectreTag", "Shadow-black. Top-exit thunder."),
			EApexCarClass::S, EApexBodyStyle::Prototype, 372.f, 2.25f, 0.72f, 0.92f, 1290.f, FVector(506, 190, 112), 36.f,
			FLinearColor(0.003f, 0.003f, 0.005f), FLinearColor(1.0f, 0.62f, 0.1f), 50000),
		MakeCar("phantomx", LOCTEXT("Phantom", "HALCYON X"), LOCTEXT("PhantomTag", "Silent. Electric. The final boss."),
			EApexCarClass::S, EApexBodyStyle::Wedge, 385.f, 2.1f, 0.75f, 1.0f, 1350.f, FVector(475, 204, 104), 37.f,
			FLinearColor(0.0024f, 0.117f, 0.2086f), FLinearColor(1.0f, 0.1946f, 0.0137f), 60000),   // Kingfisher #08607E, underglow #FF7A1F
		};

		// Imported cars (catalog id == import id): the import supplies the body, size, mass and default paint.
		// Handling stats stay designer-tuned here. Cars without an import are untouched.
		for (FApexCarSpec& C : List)
		{
			const FApexCarImport* Imp = FindCarImport(C.Id);
			if (!Imp)
			{
				continue;
			}
			// BodyMesh / WheelMesh stay empty: the vehicle reads the import through ImportId, and if the body fails
			// to load the placeholder path must not pick up a lone imported wheel scaled to placeholder geometry.
			C.ImportId = Imp->Id;
			C.BodyExtent = FVector(Imp->Length, Imp->Width, Imp->Height);
			C.WheelRadius = 0.25f * (Imp->WheelRadius[0] + Imp->WheelRadius[1] + Imp->WheelRadius[2] + Imp->WheelRadius[3]);
			if (Imp->MassKg > 300.f)
			{
				C.MassKg = Imp->MassKg;
			}
			if (const FApexCarPaintVariant* P = Imp->GetPaint(Imp->DefaultPaint))
			{
				C.DefaultPaint = P->Base;
				C.AccentGlow = P->Underglow;
			}
		}
		return List;
	}();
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
		LOCTEXT("R5", "STATIC"), LOCTEXT("R6", "NIGHTJAR"), LOCTEXT("R7", "CINDER"), LOCTEXT("R8", "SOLSTICE"),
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

const TArray<ApexCatalog::FPaintChoice>& ApexCatalog::GetCarPaints(int32 CarIndex)
{
	static const TArray<TArray<FPaintChoice>> All = []
	{
		const FText SharedNames[] = {
			LOCTEXT("PaintRed", "SIGNAL RED"), LOCTEXT("PaintOrange", "EMBER ORANGE"), LOCTEXT("PaintYellow", "TAXI YELLOW"),
			LOCTEXT("PaintGreen", "GO GREEN"), LOCTEXT("PaintCyan", "BAY CYAN"), LOCTEXT("PaintBlue", "DEEP BLUE"),
			LOCTEXT("PaintViolet", "ULTRAVIOLET"), LOCTEXT("PaintPink", "HOT PINK"), LOCTEXT("PaintWhite", "PURE WHITE"),
			LOCTEXT("PaintSilver", "STEEL SILVER"), LOCTEXT("PaintBlack", "GLOSS BLACK") };
		TArray<TArray<FPaintChoice>> Out;
		for (const FApexCarSpec& Car : GetCars())
		{
			TArray<FPaintChoice>& List = Out.AddDefaulted_GetRef();
			if (const FApexCarImport* Imp = FindCarImport(Car.ImportId))
			{
				for (const FApexCarPaintVariant& V : Imp->Paints)
				{
					List.Add({ FText::FromString(V.Name.ToUpper()), V.Base });
				}
			}
			const TArray<FLinearColor>& Shared = GetPaintSwatches();
			for (int32 i = 0; i < Shared.Num(); ++i)
			{
				// Two swatches the eye cannot tell apart are one choice too many (compared in display space).
				const FColor A = Shared[i].ToFColor(true);
				const bool bClose = List.ContainsByPredicate([A](const FPaintChoice& C)
				{
					const FColor B = C.Base.ToFColor(true);
					return FMath::Abs(int32(A.R) - B.R) + FMath::Abs(int32(A.G) - B.G) + FMath::Abs(int32(A.B) - B.B) < 90;
				});
				if (!bClose)
				{
					List.Add({ i < UE_ARRAY_COUNT(SharedNames) ? SharedNames[i] : FText::GetEmpty(), Shared[i] });
				}
			}
			if (!List.ContainsByPredicate([&Car](const FPaintChoice& C) { return C.Base.Equals(Car.DefaultPaint, 0.01f); }))
			{
				List.Insert({ LOCTEXT("PaintFactory", "FACTORY"), Car.DefaultPaint }, 0);
			}
		}
		return Out;
	}();
	return All[FMath::Clamp(CarIndex, 0, All.Num() - 1)];
}

const ApexCatalog::FTrackCard& ApexCatalog::GetTrackCard(FName Id)
{
	static const TMap<FName, FTrackCard> Cards = []
	{
		TMap<FName, FTrackCard> M;
		FTrackCard& Harbor = M.Add("neon_harbor");
		Harbor.Setting = LOCTEXT("HarborSetting", "NIGHT  ·  WET ROAD");
		Harbor.Difficulty = 4;   // a 62 m hairpin, a 15 m wide rooftop, walls everywhere
		Harbor.DifficultyText = LOCTEXT("DiffHard", "HARD");
		Harbor.Pictures = { TEXT("T_Track_NeonHarbor_1"), TEXT("T_Track_NeonHarbor_2"), TEXT("T_Track_NeonHarbor_3") };
		FTrackCard& Canyon = M.Add("solar_canyon");
		Canyon.Setting = LOCTEXT("CanyonSetting", "GOLDEN HOUR  ·  DRY ROAD");
		Canyon.Difficulty = 3;   // 24 m wide, no corner under 150 m off the shortcut, but two blind mesa jumps
		Canyon.DifficultyText = LOCTEXT("DiffMedium", "MEDIUM");
		Canyon.Pictures = { TEXT("T_Track_SolarCanyon_1"), TEXT("T_Track_SolarCanyon_2"), TEXT("T_Track_SolarCanyon_3") };
		return M;
	}();
	static const FTrackCard Empty;
	const FTrackCard* Found = Cards.Find(Id);
	return Found ? *Found : Empty;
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
