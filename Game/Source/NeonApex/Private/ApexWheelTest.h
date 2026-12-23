// NITRO RIFT — wheel close-ups and numbers (test runs only, see ApexWheelTest.cpp).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "ApexWheelTest.generated.h"

class AApexVehicle;
class ACameraActor;

UCLASS()
class UApexWheelTest : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& World) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UApexWheelTest, STATGROUP_Tickables); }

private:
	struct FStep
	{
		FString Name;
		FString What;
		float Kmh = 0.f;
		int32 Wheel = -1;      // "drift@0": film this wheel instead of -ApexWheelIndex
	};

	void BuildSteps();
	void BeginStep();
	void TickStep(float Dt);
	void Drive(const FStep& S);
	void Aim(const FVector& Hub, const FVector& Fwd, const FVector& Out, const FVector& Up, float Radius);
	bool AimAtInstance(const FVector& Near);
	void Shot(int32 Frame);
	void HideNextAt(const FVector& Hub);
	void Record(const AApexVehicle* Car, const TCHAR* Who, float Dt);
	void Finish();

	TArray<FStep> Steps;
	TArray<FName> Cars;
	int32 CarIndex = 0;
	int32 StepIndex = -1;
	float StepTime = 0.f;
	int32 StepFrame = 0;
	int32 ShotsLeft = 0;
	int32 ShotIndex = 0;
	int32 WheelIndex = 0;
	float StartDistance = 0.f;
	float ShotDist = 170.f;
	bool bDone = false;
	bool bShots = true;
	bool bLogOnly = false;
	FString Prefix;
	TArray<FString> Rows;
	// -ApexWheelPerf: blur on / off in blocks of a few frames, so that a busy machine hits both alike
	bool bPerf = false;
	int32 PerfFrame = 0;
	TArray<float> PerfGpu, PerfRender;          // this block
	TArray<float> BlockGpu[2], BlockRender[2];   // block medians, [blur on]
	double Clock = 0.0;
	TMap<FString, float> LastAngle;
	UPROPERTY() TObjectPtr<ACameraActor> Cam;
	TWeakObjectPtr<AActor> Subject;
};
