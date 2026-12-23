// NITRO RIFT — image lab: same-spot, in-motion A/B of picture settings with GPU cost (test runs only).
//
//   -ApexImageLab=<file> on a -ApexQuickRace run. The camera chases the posed player car along the road at a fixed
//   speed with a fixed 1/60 s step, so every variant renders exactly the same frames: the shot is taken at the same
//   metre of road, in full motion, and the GPU time is averaged over the same stretch just before it.
//
// File format, one entry per line ('#' comments):
//   spot <name> | <road> <control point> <offset m> <lateral m> <km/h>
//   var  <name> | <command>; <command>; ...
// A command is a console variable and its value (restored after the variant), or:
//   @out WxH                         window / output size (stays until the next @out)
//   @look new|old <speed> <nitro> <shock>   the player camera's lens state (old = the formula before the crisp pass)
//   @shotonly / @noshot              skip the measurement / the shot
//   @pp <Field> <value>              any FPostProcessSettings float / colour-grade / bool field
//   @hud 0|1
//   @profile                         dump a ProfileGPU pass breakdown to the log
// Shots are <-ApexShotPrefix>_<track>_<spot>_<variant>.png; the log has one "ApexImageLab: RESULT" line per run.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "ApexImageLab.generated.h"

class ACameraActor;
class AApexTrack;
class AApexVehicle;
class UMaterialInstanceDynamic;

UCLASS()
class NEONAPEX_API UApexImageLab : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual bool IsTickable() const override { return bActive; }
	virtual TStatId GetStatId() const override;

private:
	struct FSpot { FString Name; int32 Road = 0; int32 Point = 0; float OffM = 0.f; float LatM = 0.f; float Kmh = 300.f; };
	struct FVar { FString Name; TArray<FString> Commands; };

	bool Load(const FString& Path);
	bool Prepare();
	void StartRun();
	void EndRun();
	void Pose(float Distance, float NextDistance);

	bool bActive = false;
	bool bPrepared = false;
	bool bHud = true;
	bool bShot = true;
	bool bMeasure = true;
	bool bProfile = false;
	double StartTime = 0.0;
	int32 SpotIndex = 0;
	int32 VarIndex = -1;
	int32 Frame = 0;
	TArray<FSpot> Spots;
	TArray<FVar> Vars;
	TArray<TPair<FString, FString>> Undo;
	TArray<TPair<FString, FString>> PPOverrides;
	TArray<float> Gpu;
	TArray<float> Wall;
	TArray<float> Upscale;   // MetalFX's own command buffer
	double LastWall = 0.0;
	TWeakObjectPtr<AApexTrack> Track;
	UPROPERTY() TObjectPtr<ACameraActor> Cam;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> SpeedMID;
	UPROPERTY() TArray<TObjectPtr<AApexVehicle>> Cars;
	TArray<float> RideOffset;
};
