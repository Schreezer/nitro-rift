#include "ApexUIStyle.h"
#include "ApexCatalog.h"
#include "Engine/Texture2D.h"
#include "Styling/CoreStyle.h"
#include "Brushes/SlateColorBrush.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Brushes/SlateNoResource.h"
#include "Math/TransformCalculus2D.h"
#include "Misc/CString.h"

#define LOCTEXT_NAMESPACE "ApexUI"

FSlateFontInfo ApexUI::Font(EApexFont Style, int32 Size)
{
	const int32 S = FMath::Max(Size, 6);
	switch (Style)
	{
	case EApexFont::Display: return FCoreStyle::GetDefaultFontStyle("BoldCondensed", S);
	case EApexFont::Bold:    return FCoreStyle::GetDefaultFontStyle("Bold", S);
	case EApexFont::Italic:  return FCoreStyle::GetDefaultFontStyle("Italic", S);
	case EApexFont::Light:   return FCoreStyle::GetDefaultFontStyle("Light", S);
	case EApexFont::Regular:
	default:                 return FCoreStyle::GetDefaultFontStyle("Regular", S);
	}
}

FSlateFontInfo ApexUI::FontEx(EApexFont Style, int32 Size, int32 LetterSpacing, int32 OutlineSize, const FLinearColor& OutlineColor)
{
	FSlateFontInfo Info = Font(Style, Size);
	Info.LetterSpacing = LetterSpacing;
	if (OutlineSize > 0)
	{
		Info.OutlineSettings.OutlineSize = OutlineSize;
		Info.OutlineSettings.OutlineColor = OutlineColor;
	}
	return Info;
}

const FSlateBrush* ApexUI::WhiteBrush()
{
	static const FSlateColorBrush Brush(FLinearColor::White);
	return &Brush;
}

const FSlateBrush* ApexUI::RoundedBrush()
{
	static const FSlateRoundedBoxBrush Brush(FLinearColor::White, 6.f); // UE-API-CHECK: FSlateRoundedBoxBrush(Color, Radius) ctor
	return &Brush;
}

const FSlateBrush* ApexUI::SmallRoundedBrush()
{
	static const FSlateRoundedBoxBrush Brush(FLinearColor::White, 3.f);
	return &Brush;
}

const FSlateBrush* ApexUI::DotBrush()
{
	static const FSlateRoundedBoxBrush Brush(FLinearColor::White);   // no radius given: half the height
	return &Brush;
}

const FSlateBrush* ApexUI::PanelBrush()
{
	// UE-API-CHECK: FSlateRoundedBoxBrush(Color, Radius, OutlineColor, OutlineWidth) ctor
	static const FSlateRoundedBoxBrush Brush(PanelNavy, 10.f, FLinearColor(0.0f, 0.88f, 1.0f, 0.28f), 1.f);
	return &Brush;
}

const FSlateBrush* ApexUI::NoBrush()
{
	static const FSlateNoResource Brush;
	return &Brush;
}

namespace
{
	/** Image brush for an imported UI texture (cached; the texture is rooted so the brush never dangles). */
	const FSlateBrush* TextureBrush(const FString& AssetName, const TCHAR* Folder, float DisplayScale)
	{
		static TMap<FString, TSharedPtr<FSlateBrush>> Cache;
		if (const TSharedPtr<FSlateBrush>* Found = Cache.Find(AssetName))
		{
			return Found->Get();
		}
		TSharedPtr<FSlateBrush> Brush;
		const FString Path = FString::Printf(TEXT("/Game/NeonApex/Imported/%s/%s.%s"), Folder, *AssetName, *AssetName);
		if (UTexture2D* Tex = LoadObject<UTexture2D>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			Tex->AddToRoot();
			Tex->SetForceMipLevelsToBeResident(86400.f); // UI art: keep the full mip chain resident
			Brush = MakeShared<FSlateBrush>();
			Brush->SetResourceObject(Tex);
			Brush->DrawAs = ESlateBrushDrawType::Image;
			Brush->SetImageSize(FVector2D(Tex->GetSizeX(), Tex->GetSizeY()) * DisplayScale);
		}
		Cache.Add(AssetName, Brush);
		return Brush.Get();
	}

	/** Rooted HUD kit textures by relative path (null entries remember a missing import). */
	TMap<FString, UTexture2D*>& HudTextureCache()
	{
		static TMap<FString, UTexture2D*> Cache;
		return Cache;
	}

	/** car.json "name" of a garage car ("NovaZero"): from its import, else the id with word starts capitalised. */
	FString CarArtName(const FApexCarSpec& Car)
	{
		if (const FApexCarImport* Imp = ApexCatalog::FindCarImport(Car.ImportId.IsNone() ? Car.Id : Car.ImportId))
		{
			if (!Imp->AssetName.IsEmpty())
			{
				return Imp->AssetName;
			}
		}
		static const TMap<FName, FString> Known = {
			{ TEXT("novazero"), TEXT("NovaZero") }, { TEXT("phantomx"), TEXT("PhantomX") },
		};
		if (const FString* Name = Known.Find(Car.Id))
		{
			return *Name;
		}
		FString Out = Car.Id.ToString();
		if (Out.Len() > 0)
		{
			Out[0] = FChar::ToUpper(Out[0]);
		}
		return Out;
	}
}

const FSlateBrush* ApexUI::CarArtBrush(const FApexCarSpec& Car, EApexCarArt Kind)
{
	const TCHAR* Prefix = Kind == EApexCarArt::Card ? TEXT("T_UI_CarCard_") : (Kind == EApexCarArt::Thumb ? TEXT("T_UI_CarThumb_") : TEXT("T_UI_CarIcon_"));
	// Cards and icons are authored @2x; thumbnails at 1x.
	return TextureBrush(Prefix + CarArtName(Car), TEXT("ui/icons/cars"), Kind == EApexCarArt::Thumb ? 1.f : 0.5f);
}

const FSlateBrush* ApexUI::ClassBadgeBrush(EApexCarClass Class)
{
	const FString Letter = ClassLetter(Class).ToString();
	return Letter.IsEmpty() ? nullptr : TextureBrush(TEXT("T_UI_ClassBadge_") + Letter, TEXT("ui/hud/badges"), 0.5f);
}

UTexture2D* ApexUI::HudTexture(const TCHAR* RelPath)
{
	TMap<FString, UTexture2D*>& Cache = HudTextureCache();
	const FString Key(RelPath);
	if (UTexture2D* const* Found = Cache.Find(Key))
	{
		return *Found;
	}
	FString Name;
	if (!Key.Split(TEXT("/"), nullptr, &Name, ESearchCase::CaseSensitive, ESearchDir::FromEnd))
	{
		Name = Key;
	}
	const FString Path = FString::Printf(TEXT("/Game/NeonApex/Imported/ui/hud/%s.%s"), *Key, *Name);
	UTexture2D* Tex = LoadObject<UTexture2D>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (Tex)
	{
		Tex->AddToRoot();
	}
	Cache.Add(Key, Tex);
	return Tex;
}

const FButtonStyle& ApexUI::InvisibleButtonStyle()
{
	static const FButtonStyle Style = FButtonStyle()
		.SetNormal(FSlateNoResource())
		.SetHovered(FSlateNoResource())
		.SetPressed(FSlateNoResource())
		.SetDisabled(FSlateNoResource())
		.SetNormalPadding(FMargin(0.f))
		.SetPressedPadding(FMargin(0.f));
	return Style;
}

FSlateRenderTransform ApexUI::Skew(float Degrees)
{
	return MakeTransform(1.f, Degrees, FVector2D::ZeroVector);
}

FSlateRenderTransform ApexUI::MakeTransform(float Scale, float SkewDegrees, const FVector2D& Translation)
{
	// Row-vector convention (UE TMatrix2x2): x' = x*m00 + y*m10, y' = x*m01 + y*m11.
	// Slate Y points down, so leaning the top of the glyphs right means x' = x - tan(a) * y.
	const float Sh = -FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(SkewDegrees, -45.f, 45.f)));
	// UE-API-CHECK: FSlateRenderTransform is TTransform2<float> with an explicit (FMatrix2x2, FVector2f) ctor.
	return FSlateRenderTransform(FMatrix2x2(Scale, 0.f, Scale * Sh, Scale), FVector2f(float(Translation.X), float(Translation.Y)));
}

FLinearColor ApexUI::WithAlpha(const FLinearColor& C, float A)
{
	return FLinearColor(C.R, C.G, C.B, FMath::Clamp(A, 0.f, 1.f));
}

float ApexUI::Pulse(double Time, float Hz, float Min, float Max)
{
	const float S = 0.5f + 0.5f * FMath::Sin(float(FMath::Fmod(Time * Hz, 1.0) * 2.0 * PI));
	return FMath::Lerp(Min, Max, S);
}

FLinearColor ApexUI::ClassColor(EApexCarClass Class)
{
	switch (Class)
	{
	case EApexCarClass::D: return FLinearColor(0.45f, 0.55f, 0.75f);
	case EApexCarClass::C: return FLinearColor(0.15f, 0.95f, 0.45f);
	case EApexCarClass::B: return Cyan;
	case EApexCarClass::A: return Magenta;
	case EApexCarClass::S: return Gold;
	default:               return White;
	}
}

FLinearColor ApexUI::PositionColor(int32 Position)
{
	switch (Position)
	{
	case 1:  return Gold;
	case 2:  return FLinearColor(0.78f, 0.85f, 1.0f);
	case 3:  return FLinearColor(1.0f, 0.5f, 0.2f);
	default: return Cyan;
	}
}

float ApexUI::EaseOutCubic(float T)
{
	T = FMath::Clamp(T, 0.f, 1.f);
	const float U = 1.f - T;
	return 1.f - U * U * U;
}

float ApexUI::EaseOutBack(float T, float Overshoot)
{
	T = FMath::Clamp(T, 0.f, 1.f);
	const float C3 = Overshoot + 1.f;
	const float U = T - 1.f;
	return 1.f + C3 * U * U * U + Overshoot * U * U;
}

float ApexUI::EaseInOut(float T)
{
	T = FMath::Clamp(T, 0.f, 1.f);
	return T * T * (3.f - 2.f * T);
}

FText ApexUI::ClassLabel(EApexCarClass Class)
{
	return FText::Format(LOCTEXT("ClassFmt", "CLASS {0}"), ClassLetter(Class));
}

FText ApexUI::ClassLetter(EApexCarClass Class)
{
	switch (Class)
	{
	case EApexCarClass::D: return LOCTEXT("ClassD", "D");
	case EApexCarClass::C: return LOCTEXT("ClassC", "C");
	case EApexCarClass::B: return LOCTEXT("ClassB", "B");
	case EApexCarClass::A: return LOCTEXT("ClassA", "A");
	case EApexCarClass::S: return LOCTEXT("ClassS", "S");
	default:               return FText::GetEmpty();
	}
}

void ApexUI::FormatRaceTimeBuf(TCHAR* Buffer, int32 BufferLen, float Seconds)
{
	if (!Buffer || BufferLen <= 0)
	{
		return;
	}
	if (Seconds <= 0.f)
	{
		FCString::Strncpy(Buffer, TEXT("-:--.--"), BufferLen);
		return;
	}
	const int32 Total = FMath::FloorToInt(Seconds * 100.f);
	const int32 Minutes = Total / 6000;
	const int32 Secs = (Total / 100) % 60;
	const int32 Cents = Total % 100;
	FCString::Snprintf(Buffer, BufferLen, TEXT("%d:%02d.%02d"), Minutes, Secs, Cents);
}

FText ApexUI::FormatRaceTime(float Seconds)
{
	TCHAR Buf[32];
	FormatRaceTimeBuf(Buf, UE_ARRAY_COUNT(Buf), Seconds);
	return FText::FromString(FString(Buf));
}

FText ApexUI::FormatNumber(int32 N)
{
	return FText::AsNumber(N);
}

FText ApexUI::FormatCredits(int32 Credits)
{
	return FText::Format(LOCTEXT("CreditsFmt", "{0} CR"), FText::AsNumber(Credits));
}

FText ApexUI::Ordinal(int32 Position)
{
	const int32 Mod100 = Position % 100;
	const int32 Mod10 = Position % 10;
	FText Suffix = LOCTEXT("OrdTh", "TH");
	if (Mod100 < 11 || Mod100 > 13)
	{
		if (Mod10 == 1) { Suffix = LOCTEXT("OrdSt", "ST"); }
		else if (Mod10 == 2) { Suffix = LOCTEXT("OrdNd", "ND"); }
		else if (Mod10 == 3) { Suffix = LOCTEXT("OrdRd", "RD"); }
	}
	return FText::Format(LOCTEXT("OrdinalFmt", "{0}{1}"), FText::AsNumber(Position), Suffix);
}

FText ApexUI::Laps(int32 Count)
{
	return Count == 1 ? LOCTEXT("OneLap", "1 LAP") : FText::Format(LOCTEXT("LapsFmt", "{0} LAPS"), FText::AsNumber(Count));
}

float ApexUI::StatTopSpeed01(const FApexCarSpec& Spec)
{
	return FMath::Clamp((Spec.TopSpeedKmh - 180.f) / 220.f, 0.05f, 1.f);
}

float ApexUI::StatAccel01(const FApexCarSpec& Spec)
{
	// Lower 0-100 time is better.
	return FMath::Clamp((5.0f - Spec.Accel0To100) / 3.2f, 0.05f, 1.f);
}

float ApexUI::StatHandling01(const FApexCarSpec& Spec)
{
	return FMath::Clamp(Spec.Handling, 0.05f, 1.f);
}

float ApexUI::StatNitro01(const FApexCarSpec& Spec)
{
	return FMath::Clamp(Spec.Nitro, 0.05f, 1.f);
}

#undef LOCTEXT_NAMESPACE
