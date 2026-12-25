// NEON APEX — runtime-built Enhanced Input setup (system 1: vehicle). No input assets: every UInputAction and the
// UInputMappingContext are created with NewObject and mapped to keyboard + gamepad keys here.
//
//   Throttle   W / Up / RT                  Brake/Reverse  S / Down / LT
//   Steer      A D / Left Right / LS-X      Handbrake      Space / RB / A (face bottom)
//   Nitro      Shift / N / LB / X (face left)  Air roll    Q E / RS-X
//   Respawn    R / Y (face top)             Camera         C / B (face right)
//   Pause      Esc / P / Start
#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "InputCoreTypes.h"
#include "ApexInputConfig.generated.h"

class UInputAction;
class UInputMappingContext;

UCLASS()
class NEONAPEX_API UApexInputConfig : public UObject
{
	GENERATED_BODY()

public:
	/** Create a fully built config (actions + mapping context) owned by Outer. */
	static UApexInputConfig* Create(UObject* Outer);

	/** Builds the actions and mappings. Idempotent. */
	void Build();

	UPROPERTY(Transient) TObjectPtr<UInputMappingContext> MappingContext;

	UPROPERTY(Transient) TObjectPtr<UInputAction> Throttle;    // Axis1D 0..1
	UPROPERTY(Transient) TObjectPtr<UInputAction> Brake;       // Axis1D 0..1
	UPROPERTY(Transient) TObjectPtr<UInputAction> Steer;       // Axis1D -1..1 (right +)
	UPROPERTY(Transient) TObjectPtr<UInputAction> Handbrake;   // Bool
	UPROPERTY(Transient) TObjectPtr<UInputAction> Nitro;       // Bool
	UPROPERTY(Transient) TObjectPtr<UInputAction> AirRoll;     // Axis1D -1..1 (right +)
	UPROPERTY(Transient) TObjectPtr<UInputAction> Respawn;     // Bool (pressed)
	UPROPERTY(Transient) TObjectPtr<UInputAction> CameraCycle; // Bool (pressed)
	UPROPERTY(Transient) TObjectPtr<UInputAction> Pause;       // Bool (pressed), triggers while paused

	/** Gamepad stick / trigger dead zone. */
	static constexpr float StickDeadZone = 0.15f;
	static constexpr float TriggerDeadZone = 0.06f;

private:
	UInputAction* MakeAction(const TCHAR* Name, bool bAxis, bool bTriggerWhenPaused = false);
	void Map(UInputAction* Action, const FKey& Key, bool bNegate = false, float DeadZone = 0.f);

	bool bBuilt = false;
};

/** The gamepad in the player's hands: button names as printed on it. */
namespace ApexPad
{
	/** True once a DualSense or DualShock has been the last pad used. */
	NEONAPEX_API bool IsPlayStation();
	/** The button named by its Xbox label ("A", "RT", "LB" ...) as this pad calls it ("CROSS", "R2", "L1" ...). Other texts come back unchanged. */
	NEONAPEX_API FText Label(const FText& XboxLabel);
}
