#include "ApexInputConfig.h"
#include "GameFramework/InputDeviceSubsystem.h"
#include "GameFramework/InputSettings.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"

#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "InputCoreTypes.h"

UApexInputConfig* UApexInputConfig::Create(UObject* Outer)
{
	UApexInputConfig* Config = NewObject<UApexInputConfig>(Outer ? Outer : GetTransientPackage(), TEXT("ApexInputConfig"));
	Config->Build();
	return Config;
}

UInputAction* UApexInputConfig::MakeAction(const TCHAR* Name, bool bAxis, bool bTriggerWhenPaused)
{
	UInputAction* Action = NewObject<UInputAction>(this, Name);
	Action->ValueType = bAxis ? EInputActionValueType::Axis1D : EInputActionValueType::Boolean;
	Action->bTriggerWhenPaused = bTriggerWhenPaused; // UE-API-CHECK: UInputAction::bTriggerWhenPaused (5.1+)
	Action->bConsumeInput = true;
	return Action;
}

void UApexInputConfig::Map(UInputAction* Action, const FKey& Key, bool bNegate, float DeadZone)
{
	if (!Action || !MappingContext)
	{
		return;
	}
	FEnhancedActionKeyMapping& Mapping = MappingContext->MapKey(Action, Key);
	if (DeadZone > 0.f)
	{
		UInputModifierDeadZone* DZ = NewObject<UInputModifierDeadZone>(MappingContext);
		DZ->LowerThreshold = DeadZone;
		DZ->UpperThreshold = 1.f;
		DZ->Type = EDeadZoneType::Axial;
		Mapping.Modifiers.Add(DZ); // UE-API-CHECK: FEnhancedActionKeyMapping::Modifiers is a public TArray<TObjectPtr<UInputModifier>>
	}
	if (bNegate)
	{
		UInputModifierNegate* Neg = NewObject<UInputModifierNegate>(MappingContext);
		Neg->bX = true;
		Neg->bY = true;
		Neg->bZ = true;
		Mapping.Modifiers.Add(Neg);
	}
}

void UApexInputConfig::Build()
{
	if (bBuilt)
	{
		return;
	}
	bBuilt = true;

	MappingContext = NewObject<UInputMappingContext>(this, TEXT("IMC_ApexDriving"));

	Throttle = MakeAction(TEXT("IA_Throttle"), true);
	Brake = MakeAction(TEXT("IA_Brake"), true);
	Steer = MakeAction(TEXT("IA_Steer"), true);
	Handbrake = MakeAction(TEXT("IA_Handbrake"), false);
	Nitro = MakeAction(TEXT("IA_Nitro"), false);
	AirRoll = MakeAction(TEXT("IA_AirRoll"), true);
	Respawn = MakeAction(TEXT("IA_Respawn"), false);
	CameraCycle = MakeAction(TEXT("IA_Camera"), false);
	Pause = MakeAction(TEXT("IA_Pause"), false, /*bTriggerWhenPaused*/ true);

	// Opposite keys cancel (A + D = straight on, Q + E = no roll), as players expect. The default keeps whichever key
	// has the larger value, so holding both steered hard one way. Key + stick add up; the controller clamps to -1..1.
	Steer->AccumulationBehavior = EInputActionAccumulationBehavior::Cumulative;   // UE-API-CHECK: UInputAction::AccumulationBehavior (5.1+)
	AirRoll->AccumulationBehavior = EInputActionAccumulationBehavior::Cumulative;

	// Throttle: digital keys give 1, the trigger is analog.
	Map(Throttle, EKeys::W);
	Map(Throttle, EKeys::Up);
	Map(Throttle, EKeys::Gamepad_RightTriggerAxis, false, TriggerDeadZone);

	// Brake / reverse
	Map(Brake, EKeys::S);
	Map(Brake, EKeys::Down);
	Map(Brake, EKeys::Gamepad_LeftTriggerAxis, false, TriggerDeadZone);

	// Steer: right positive. Keys left get Negate; the stick X axis is already signed.
	Map(Steer, EKeys::D);
	Map(Steer, EKeys::Right);
	Map(Steer, EKeys::A, true);
	Map(Steer, EKeys::Left, true);
	Map(Steer, EKeys::Gamepad_LeftX, false, StickDeadZone);

	// Handbrake / drift
	Map(Handbrake, EKeys::SpaceBar);
	Map(Handbrake, EKeys::Gamepad_RightShoulder);
	Map(Handbrake, EKeys::Gamepad_FaceButton_Bottom);

	// Nitro
	Map(Nitro, EKeys::LeftShift);
	Map(Nitro, EKeys::RightShift);
	Map(Nitro, EKeys::N);
	Map(Nitro, EKeys::Gamepad_LeftShoulder);
	Map(Nitro, EKeys::Gamepad_FaceButton_Left);

	// Air roll: E rolls right, Q rolls left, right stick X.
	Map(AirRoll, EKeys::E);
	Map(AirRoll, EKeys::Q, true);
	Map(AirRoll, EKeys::Gamepad_RightX, false, StickDeadZone);

	// One-shots
	Map(Respawn, EKeys::R);
	Map(Respawn, EKeys::Gamepad_FaceButton_Top);
	Map(CameraCycle, EKeys::C);
	Map(CameraCycle, EKeys::Gamepad_FaceButton_Right);
	// Esc pauses in packaged builds; in PIE the editor's Stop shortcut eats Esc first, so P and gamepad Start
	// (Gamepad_Special_Right) are the reliable pause keys there.
	Map(Pause, EKeys::Escape);
	Map(Pause, EKeys::P);
	Map(Pause, EKeys::Gamepad_Special_Right);
}

bool ApexPad::IsPlayStation()
{
	static bool bPlayStation = false;
	if (const UInputDeviceSubsystem* Devices = UInputDeviceSubsystem::Get())
	{
		const FHardwareDeviceIdentifier Id = Devices->GetMostRecentlyUsedHardwareDevice(IPlatformInputDeviceMapper::Get().GetPrimaryPlatformUser());
		if (Id.PrimaryDeviceType == EHardwareDevicePrimaryType::Gamepad)   // the keyboard in between changes nothing
		{
			const FString Name = Id.HardwareDeviceIdentifier.ToString() + Id.InputClassName.ToString();
			// Linux passes on SDL's name for the pad, which can be "PS4 Controller" or "PS5 Controller".
			bPlayStation = Name.Contains(TEXT("DualSense")) || Name.Contains(TEXT("DualShock"))
				|| Name.Contains(TEXT("PS4")) || Name.Contains(TEXT("PS5")) || Name.Contains(TEXT("PlayStation"));
		}
	}
	return bPlayStation;
}

FText ApexPad::Label(const FText& XboxLabel)
{
	if (XboxLabel.IsEmpty() || !IsPlayStation())
	{
		return XboxLabel;
	}
	static const TPair<const TCHAR*, FText> Names[] = {
		{ TEXT("A"), NSLOCTEXT("ApexPad", "Cross", "CROSS") }, { TEXT("B"), NSLOCTEXT("ApexPad", "Circle", "CIRCLE") },
		{ TEXT("X"), NSLOCTEXT("ApexPad", "Square", "SQUARE") }, { TEXT("Y"), NSLOCTEXT("ApexPad", "Triangle", "TRIANGLE") },
		{ TEXT("RT"), NSLOCTEXT("ApexPad", "R2", "R2") }, { TEXT("LT"), NSLOCTEXT("ApexPad", "L2", "L2") },
		{ TEXT("RB"), NSLOCTEXT("ApexPad", "R1", "R1") }, { TEXT("LB"), NSLOCTEXT("ApexPad", "L1", "L1") },
	};
	const FString& Label = XboxLabel.ToString();
	for (const TPair<const TCHAR*, FText>& N : Names)
	{
		if (Label == N.Key)
		{
			return N.Value;
		}
	}
	return XboxLabel;
}
