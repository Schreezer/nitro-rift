// STUB so the module links during Phase 0. Agent A replaces this file with the real registry.
#include "ApexAssetRegistry.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Dom/JsonObject.h"

UApexAssetRegistry* UApexAssetRegistry::Get(const UObject* WorldContext)
{
	if (const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr)
	{
		if (UGameInstance* GI = World->GetGameInstance())
		{
			if (UApexAssetRegistry* R = GI->GetSubsystem<UApexAssetRegistry>())
			{
				return R;
			}
		}
	}
	static UApexAssetRegistry* Fallback = nullptr;
	if (!Fallback)
	{
		Fallback = NewObject<UApexAssetRegistry>(GetTransientPackage());
		Fallback->AddToRoot();
	}
	return Fallback;
}

void UApexAssetRegistry::Initialize(FSubsystemCollectionBase& Collection) { Super::Initialize(Collection); }
void UApexAssetRegistry::Reload() {}
bool UApexAssetRegistry::IsAvailable() const { return bAvailable; }
bool UApexAssetRegistry::HasGroup(FName GroupSlug) const { return Groups.Contains(GroupSlug); }
const FApexAssetEntry* UApexAssetRegistry::Find(FName AssetName) const { return Entries.Find(AssetName); }
UStaticMesh* UApexAssetRegistry::GetMesh(FName) { return nullptr; }
UTexture* UApexAssetRegistry::GetTexture(FName) { return nullptr; }
TArray<FName> UApexAssetRegistry::FindNames(FName, const FString&) const { return {}; }
int32 UApexAssetRegistry::NumVariants(EApexPiece) { return 0; }
UStaticMesh* UApexAssetRegistry::GetPiece(EApexPiece, int32) { return nullptr; }
UStaticMesh* UApexAssetRegistry::PickPiece(EApexPiece, FRandomStream&) { return nullptr; }
FName UApexAssetRegistry::GetPieceGroup(EApexPiece, int32) { return NAME_None; }
UMaterialInterface* UApexAssetRegistry::GetSlotMaterial(FName, FName) { return nullptr; }
void UApexAssetRegistry::ApplySlotMaterials(UMeshComponent*, FName) {}
TSharedPtr<FJsonObject> UApexAssetRegistry::GetDataFile(const FString&) { return nullptr; }
bool UApexAssetRegistry::GetTrafficInfo(FName, FApexTrafficVehicleInfo&) { return false; }

namespace ApexWorldFlags
{
	bool UseImportedStartGantry(const UObject*) { return false; }
	bool UseImportedTunnelPortals(const UObject*) { return false; }
	bool UseImportedPillars(const UObject*) { return false; }
	float GetWorldDensity() { return 1.f; }
}
