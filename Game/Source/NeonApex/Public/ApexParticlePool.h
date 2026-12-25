// NEON APEX - pooled instanced-mesh particles (system 2: FX & audio).
//
// A fixed-capacity CPU particle system rendered through one UInstancedStaticMeshComponent:
//   - the ISM uses absolute transforms at the world origin, so instance transforms are world transforms;
//   - every live particle has position, velocity, life, size-over-life, colour/opacity, gravity, drag,
//     optional ground bounce, and an orientation mode (tumble, align to velocity, fixed);
//   - Tick() writes all instance transforms in one BatchUpdateInstancesTransforms call (render state
//     dirtied once); dead instances are parked at zero scale near the owner so bounds stay tight;
//   - per-instance custom data (4 floats: R, G, B, Opacity) is written for materials that read it
//     (M_Apex_Smoke). With materials that don't, fades are done by shrinking instead;
//   - the ISM is hidden while nothing is alive, so idle pools cost no draw calls.
// No allocation after Init.
#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "ApexParticlePool.generated.h"

class AActor;
class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UInstancedStaticMeshComponent;

/** How a particle is oriented each frame. Mesh local +X is the "length" axis. */
enum class EApexParticleAlign : uint8
{
	Tumble,     // Rotation * spin around SpinAxis
	Velocity,   // +X follows the velocity direction (sparks, streaks)
	Fixed,      // Rotation as spawned (rings, skid marks)
	Camera,     // flat card (Plane mesh) turned to the lens, rolled by SpinDegPerSec * age + RollRad (smoke, flashes)
	Streak,     // M_Apex_Spark card (Plane mesh): the path the spark draws on the picture during one exposure, a hair wide.
	            // Color = heat, kind, gain, opacity. Width and length are held between limits in picture lines (SetLens).
};

/** Everything needed to spawn one particle. Plain struct: fill the fields you care about. */
struct FApexParticleSpawn
{
	FVector Location = FVector::ZeroVector;
	FVector Velocity = FVector::ZeroVector;
	float Life = 1.f;                         // seconds
	float Size0 = 20.f;                       // cm at birth (mesh is assumed 100 cm)
	float Size1 = 20.f;                       // cm at death (eased-out growth)
	float Aspect = 1.f;                       // length (local X) multiplier
	float StretchPerSpeed = 0.f;              // extra X length in cm per cm/s of speed (Velocity align)
	FLinearColor Color = FLinearColor::White; // RGB + A (opacity, if the material reads custom data)
	float GravityZ = 0.f;                     // cm/s^2 (negative falls, positive rises)
	float Drag = 0.f;                         // 1/s, velocity *= 1 / (1 + Drag * dt)
	float GroundZ = -1.0e9f;                  // bounce plane (world Z) below Location; default = none
	FVector2f GroundSlope = FVector2f::ZeroVector; // rise of that plane per cm along world X / Y (sparks fly 20 m: roads climb)
	float Bounce = 0.f;                       // restitution when hitting GroundZ (0 = stick/slide)
	EApexParticleAlign Align = EApexParticleAlign::Tumble;
	FQuat Rotation = FQuat::Identity;
	FVector SpinAxis = FVector::UpVector;
	float SpinDegPerSec = 0.f;
	float RollRad = 0.f;                      // Camera align: roll at birth
	int32 Variant = 0;                        // Camera align: atlas row
	float FadeIn = 0.05f;                     // fraction of life
	float FadeOut = 0.3f;                     // fraction of life
};

/** Internal particle state for UApexParticlePool. */
struct FApexParticle
{
	FVector Pos = FVector::ZeroVector;
	FVector Vel = FVector::ZeroVector;
	FQuat Rot = FQuat::Identity;
	FVector SpinAxis = FVector::UpVector;
	FLinearColor Color = FLinearColor::White;
	float Age = 0.f;
	float Life = 0.f;
	float Size0 = 0.f;
	float Size1 = 0.f;
	float Aspect = 1.f;
	float Stretch = 0.f;
	float GravityZ = 0.f;
	float Drag = 0.f;
	float GroundZ = -1.0e9f;
	FVector2f GroundSlope = FVector2f::ZeroVector;
	FVector2D Anchor = FVector2D::ZeroVector;
	float Bounce = 0.f;
	float Angle = 0.f;               // tumble so far
	bool bResting = false;           // debris that has come to lie on the road
	float SpinRad = 0.f;
	float RollRad = 0.f;
	int32 Variant = 0;
	float FadeIn = 0.05f;
	float FadeOut = 0.3f;
	EApexParticleAlign Align = EApexParticleAlign::Tumble;
	bool bAlive = false;
};

UCLASS()
class NEONAPEX_API UApexParticlePool : public UObject
{
	GENERATED_BODY()

public:
	/**
	 * Create the ISM on Owner and pre-allocate Capacity instances.
	 * @param bMaterialReadsCustomData  true if Material uses per-instance custom data 0..3 for colour/opacity
	 *                                  (fades become opacity fades); false = fades shrink the particle.
	 * @param NumCustomFloats          4 (R, G, B, opacity), or 6 for smoke cards (+ atlas row and life, roll)
	 * Returns false if no mesh is available (the pool then silently ignores Spawn calls).
	 */
	bool Init(AActor* Owner, UStaticMesh* Mesh, UMaterialInterface* Material, int32 Capacity, bool bMaterialReadsCustomData, FName DebugName, int32 NumCustomFloats = 4);

	/** Spawn one particle (recycles the oldest-ish slot when full). Returns the slot index or INDEX_NONE. */
	int32 Spawn(const FApexParticleSpawn& Params);

	/** Simulate and write instance transforms. ParkLocation: where dead instances are parked (owner location). */
	void Tick(float DeltaTime, const FVector& ParkLocation);

	/** Lens position and up axis for Camera-aligned particles; set it before Tick. */
	void SetView(const FVector& Eye, const FVector& Up) { ViewEye = Eye; ViewUp = Up; }
	void SetNearFade(float Cm) { NearFadeCm = Cm; }

	/** Streaks and flashes: how fast the lens itself moves, and how many picture lines 1 cm covers at 1 cm distance. */
	void SetLens(const FVector& EyeVelocity, float LinesPerRadian) { ViewVel = EyeVelocity; ViewLines = LinesPerRadian; }

	/** Tumbling pieces are modelled panels, not flattened cubes. */
	void SetModelledDebris() { bModelledDebris = true; }

	/** Kill every particle immediately (instances parked on the next Tick). */
	void Clear();

	/** Destroy the ISM. The pool is unusable afterwards. */
	void Release();

	/** If the pool's material is a MID, set its "Color" vector parameter (e.g. flame tier colour). */
	void SetMaterialColor(const FLinearColor& Color);

	/** Set any scalar parameter on the pool's MID (no-op for non-MID materials). */
	void SetMaterialScalar(FName Param, float Value);
	UMaterialInstanceDynamic* GetMID() const { return MID; }

	int32 GetNumAlive() const { return NumAlive; }
	int32 GetCapacity() const { return Particles.Num(); }
	bool IsValidPool() const { return ISM != nullptr && Particles.Num() > 0; }
	UInstancedStaticMeshComponent* GetISM() const { return ISM; }

private:

	void SetVisible(bool bNewVisible);

	UPROPERTY(Transient) TObjectPtr<UInstancedStaticMeshComponent> ISM;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> MID;

	TArray<FApexParticle> Particles;
	TArray<FTransform> Transforms;   // reused every frame, sized to capacity
	int32 Cursor = 0;
	int32 NumAlive = 0;
	bool bNeedsFlush = false;        // something died / was cleared: park it next tick
	bool bVisible = false;
	bool bOpacityFromCustomData = false;
	int32 CustomFloats = 4;
	FVector ViewEye = FVector::ZeroVector;
	float NearFadeCm = 0.f;                    // > 0: nothing is drawn nearer to the lens than a quarter of this, all of it beyond (SetNearFade)
	FVector ViewUp = FVector::UpVector;
	FVector ViewVel = FVector::ZeroVector;
	float ViewLines = 800.f;
	bool bModelledDebris = false;
};
