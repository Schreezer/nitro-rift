// NEON APEX — shared UI look: colours, fonts, brushes and formatting helpers (system 5: UI).
// Used by the Canvas HUD (AApexHUD) and the Slate menus (ApexMenuWidgets).
#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "Styling/SlateBrush.h"
#include "Styling/SlateTypes.h"
#include "Rendering/SlateRenderTransform.h"
#include "ApexTypes.h"

class UTexture2D;

/** Imported car art (assets-src ui/icons/cars): T_UI_CarCard_<Name> (full select card, 704x864 @2x),
 *  T_UI_CarThumb_<Name> (render only, 512x256) and T_UI_CarIcon_<Name> (render only, 552x360 @2x). */
enum class EApexCarArt : uint8
{
	Card,
	Thumb,
	Icon,
};

/** Semantic font faces. All come from the engine default composite font (Roboto family). */
enum class EApexFont : uint8
{
	Display,   // BoldCondensed: big, tight, aggressive headlines
	Bold,
	Regular,
	Italic,
	Light,
};

namespace ApexUI
{
	// --- Palette: neon synth-noir. Deep navy glass, cyan + magenta accents. ---
	inline const FLinearColor Cyan(0.0f, 0.88f, 1.0f, 1.f);
	inline const FLinearColor Magenta(1.0f, 0.06f, 0.6f, 1.f);
	inline const FLinearColor Violet(0.5f, 0.12f, 1.0f, 1.f);
	inline const FLinearColor White(1.f, 1.f, 1.f, 1.f);
	inline const FLinearColor TextDim(0.52f, 0.6f, 0.78f, 1.f);
	inline const FLinearColor TextFaint(0.28f, 0.33f, 0.48f, 1.f);
	inline const FLinearColor Gold(1.0f, 0.76f, 0.08f, 1.f);
	inline const FLinearColor Orange(1.0f, 0.4f, 0.02f, 1.f);
	inline const FLinearColor Danger(1.0f, 0.1f, 0.14f, 1.f);
	inline const FLinearColor Success(0.15f, 1.0f, 0.5f, 1.f);
	inline const FLinearColor NitroBlue(0.2f, 0.5f, 1.0f, 1.f);

	/** Panel fills (translucent). */
	inline const FLinearColor PanelNavy(0.006f, 0.012f, 0.045f, 0.84f);
	inline const FLinearColor PanelNavyLight(0.02f, 0.045f, 0.13f, 0.86f);
	inline const FLinearColor PanelDeep(0.002f, 0.004f, 0.018f, 0.93f);
	inline const FLinearColor Shadow(0.f, 0.f, 0.015f, 0.8f);

	// --- HUD kit palette (assets-src ui/hud: night #0B0E1A, cyan #19E6FF, magenta #FF2BD6, violet #7A3CFF,
	//     amber #FFB000, nitro #3FA9FF), as linear colours for the Canvas HUD. ---
	inline const FLinearColor HudNight(0.0034f, 0.0044f, 0.0103f, 1.f);
	inline const FLinearColor HudCyan(0.0097f, 0.791f, 1.0f, 1.f);
	inline const FLinearColor HudMagenta(1.0f, 0.0242f, 0.672f, 1.f);
	inline const FLinearColor HudViolet(0.195f, 0.0452f, 1.0f, 1.f);
	inline const FLinearColor HudAmber(1.0f, 0.434f, 0.f, 1.f);
	inline const FLinearColor HudNitro(0.0497f, 0.397f, 1.0f, 1.f);

	// --- Fonts ---
	NEONAPEX_API FSlateFontInfo Font(EApexFont Style, int32 Size);
	/** Same as Font() with letter spacing (1/1000 em) and an optional coloured outline. */
	NEONAPEX_API FSlateFontInfo FontEx(EApexFont Style, int32 Size, int32 LetterSpacing, int32 OutlineSize = 0, const FLinearColor& OutlineColor = FLinearColor::Black);

	// --- Brushes (static lifetime, safe to hand to Slate widgets) ---
	/** Solid white; tint it with ColorAndOpacity / BorderBackgroundColor. */
	NEONAPEX_API const FSlateBrush* WhiteBrush();
	/** White rounded box (radius 6); tint it. */
	NEONAPEX_API const FSlateBrush* RoundedBrush();
	/** White rounded box (radius 3) for chips and small swatches; tint it. */
	NEONAPEX_API const FSlateBrush* SmallRoundedBrush();
	/** White disc; tint it. */
	NEONAPEX_API const FSlateBrush* DotBrush();
	/** Deep navy translucent panel with a faint cyan hairline. Use untinted. */
	NEONAPEX_API const FSlateBrush* PanelBrush();
	/** Nothing at all (invisible). */
	NEONAPEX_API const FSlateBrush* NoBrush();
	/** Imported car art for a garage car, or null if that texture was not imported (callers keep their text UI). */
	NEONAPEX_API const FSlateBrush* CarArtBrush(const FApexCarSpec& Car, EApexCarArt Kind);
	/** Class badge (T_UI_ClassBadge_<D|C|B|A|S>, 320x320 @2x), or null if not imported. */
	NEONAPEX_API const FSlateBrush* ClassBadgeBrush(EApexCarClass Class);
	/** HUD kit texture under /Game/NeonApex/Imported/ui/hud/ (e.g. "speedometer/T_UI_HUD_Speedo_Ring"); cached and rooted.
	 *  Null when it was not imported: the Canvas HUD then draws its procedural fallback. */
	NEONAPEX_API UTexture2D* HudTexture(const TCHAR* RelPath);
	/** Button style with no visuals: we draw our own highlight around the content. */
	NEONAPEX_API const FButtonStyle& InvisibleButtonStyle();

	/** Italic lean for big type (positive = lean right). */
	NEONAPEX_API FSlateRenderTransform Skew(float Degrees);
	/** Uniform scale + italic lean + translation (Slate units) in one render transform. */
	NEONAPEX_API FSlateRenderTransform MakeTransform(float Scale, float SkewDegrees, const FVector2D& Translation);

	// --- Colour helpers ---
	NEONAPEX_API FLinearColor WithAlpha(const FLinearColor& C, float A);
	/** 0..1 sine pulse at Hz, remapped to [Min, Max]. */
	NEONAPEX_API float Pulse(double Time, float Hz, float Min = 0.f, float Max = 1.f);
	NEONAPEX_API FLinearColor ClassColor(EApexCarClass Class);
	NEONAPEX_API FLinearColor PositionColor(int32 Position);

	// --- Easing ---
	NEONAPEX_API float EaseOutCubic(float T);
	NEONAPEX_API float EaseOutBack(float T, float Overshoot = 1.9f);
	NEONAPEX_API float EaseInOut(float T);

	// --- Text / formatting (allocate: call on change, not every frame) ---
	NEONAPEX_API FText ClassLabel(EApexCarClass Class);         // "CLASS A"
	NEONAPEX_API FText ClassLetter(EApexCarClass Class);        // "A"
	NEONAPEX_API FText FormatRaceTime(float Seconds);           // "1:23.45" or "--:--.--"
	NEONAPEX_API FText FormatNumber(int32 N);                   // "12,500"
	NEONAPEX_API FText FormatCredits(int32 Credits);            // "12,500 CR"
	NEONAPEX_API FText Ordinal(int32 Position);                 // "1ST", "2ND", "11TH"
	NEONAPEX_API FText Laps(int32 Count);                       // "1 LAP", "3 LAPS"

	/** Allocation-free "M:SS.CC" into a caller buffer (for per-frame HUD text). */
	NEONAPEX_API void FormatRaceTimeBuf(TCHAR* Buffer, int32 BufferLen, float Seconds);

	// --- Garage stat normalisation (0..1, for the stat bars) ---
	NEONAPEX_API float StatTopSpeed01(const FApexCarSpec& Spec);
	NEONAPEX_API float StatAccel01(const FApexCarSpec& Spec);
	NEONAPEX_API float StatHandling01(const FApexCarSpec& Spec);
	NEONAPEX_API float StatNitro01(const FApexCarSpec& Spec);
}
