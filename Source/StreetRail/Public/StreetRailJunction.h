#pragma once

#include "Buildables/FGBuildable.h"
#include "Hologram/FGBuildableHologram.h"
#include "StreetRailViaduct.h"
#include "StreetRailJunction.generated.h"

class AFGBuildableRailroadSignal;
class AFGBuildableRailroadSwitchControl;
class AFGBuildableRailroadTrack;

// Un binario dell'incrocio: punti e tangenti di Hermite nel sistema locale (cm), dalla mesh di Blender.
USTRUCT(BlueprintType)
struct FStreetRailTrackPath
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street Rail")
    TArray<FVector> Points;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street Rail")
    TArray<FVector> Tangents;
};

// Segnale vanilla a un giunto interno: estremità sorvegliata (quella da cui arrivano i treni) e osservata.
// End 0 è l'inizio del binario, 1 la fine.
USTRUCT(BlueprintType)
struct FStreetRailSignalSpec
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street Rail")
    int32 GuardedPath = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street Rail")
    int32 GuardedEnd = 1;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street Rail")
    int32 ObservedPath = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street Rail")
    int32 ObservedEnd = 0;

    // Segnale di percorso (entrata nell'incrocio) o di blocco (uscita).
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street Rail")
    bool bPathSignal = false;
};

// Scatola d'ingombro sopra l'impalcato (cm, sistema locale).
USTRUCT(BlueprintType)
struct FStreetRailBox
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street Rail")
    FVector Center = FVector::ZeroVector;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street Rail")
    FVector Extent = FVector(100.0);

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street Rail")
    float Yaw = 0.0f;
};

// Incrocio prefabbricato: impalcato in un pezzo, binari vanilla con scambi, segnali di percorso in entrata e di blocco
// in uscita, piloni fino al terreno. Si aggancia alle estremità dei viadotti (e i viadotti alle sue).
UCLASS(Blueprintable)
class STREETRAIL_API AStreetRailJunction : public AFGBuildable
{
    GENERATED_BODY()

public:
    AStreetRailJunction();

    const TArray<FTransform>& GetPorts() const { return Ports; }
    double GetDeckWidth() const { return DeckWidth; }
    // Centro dell'incrocio in pianta (sistema locale), dai suoi ingombri: l'ologramma libero si prende da qui.
    FVector GetPlanCenter() const;
    const TArray<TObjectPtr<AFGBuildable>>& GetFixtures() const { return Fixtures; }
    int32 GetSignalCount() const { return Signals.Num(); }
    TSubclassOf<UFGRecipe> GetPathSignalRecipe() const { return PathSignalRecipe; }
    TSubclassOf<UFGRecipe> GetBlockSignalRecipe() const { return BlockSignalRecipe; }
    int32 GetPathSignalCount() const;

    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void PostLoadGame_Implementation(int32 SaveVersion, int32 GameVersion) override;
    virtual void PostSerializedFromBlueprint(bool isBlueprintWorld = false) override;
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& Props) const override;
    virtual void GetClearanceData_Implementation(TArray<FFGClearanceData>& Data) const override;
    virtual void GetChildDismantleActors_Implementation(TArray<AActor*>& Out) const override;
    virtual bool ManagedByLightweightBuildableSubsystem() const override { return false; }

    // Impalcato, cassone, piloni e lampioni su TargetActor (l'incrocio o il suo ologramma).
    void UpdateVisuals(AActor& TargetActor, const TArray<float>& Ground, bool bShowBox, bool bPreview,
        FStreetRailGeometry& Parts) const;
    // Quote locali del terreno sotto i piloni e franco minimo sotto l'impalcato, misurati da Origin.
    void MeasureGround(const AActor& Origin, TArray<float>& OutPierGround, float& OutClearance) const;
    void MakeClearance(TArray<FFGClearanceData>& Data) const;
    static bool ShowsBox(float Clearance);

protected:
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    float DeckWidth = 1200.0f;

    // Estremità agganciabili, rivolte verso l'esterno (come quelle dei viadotti).
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TArray<FTransform> Ports;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TArray<FStreetRailTrackPath> TrackPaths;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TArray<FStreetRailSignalSpec> Signals;

    // Piloni (x, y del centro; z = direzione in gradi) e lampioni (posizione del piede e direzione).
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TArray<FVector> PierPoints;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TArray<FTransform> LampPoints;

    // Punti sotto l'impalcato dove si misura il franco: il cassone sparisce se qualcosa sta più in alto del suo fondo.
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TArray<FVector> GroundSamples;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TArray<FStreetRailBox> ClearanceBoxes;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> DeckMesh;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> BoxMesh;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> PierTrunkMesh;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> PierFootMesh;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> LampMesh;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UMaterialInterface> StructureMaterial;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UMaterialInterface> TrimMaterial;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UMaterialInterface> LedOnMaterial;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UMaterialInterface> LedOffMaterial;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<AFGBuildableRailroadTrack> TrackClass;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<UFGRecipe> TrackRecipe;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<AFGBuildableRailroadSignal> BlockSignalClass;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<UFGRecipe> BlockSignalRecipe;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<AFGBuildableRailroadSignal> PathSignalClass;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<UFGRecipe> PathSignalRecipe;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<AFGBuildableRailroadSwitchControl> SwitchControlClass;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<UFGRecipe> SwitchControlRecipe;

private:
    UFUNCTION()
    void RebuildVisuals();

    UFUNCTION()
    void OnDayStateChanged(bool bIsDay);

    void SpawnFixtures();
    void ApplyMaterials(UMeshComponent& Component) const;
    void RemeasureGround();

    UPROPERTY(SaveGame, ReplicatedUsing=RebuildVisuals)
    TArray<float> PierGround;

    UPROPERTY(SaveGame, ReplicatedUsing=RebuildVisuals)
    float GroundClearance = 1.0e7f;

    // Binari, scambi e segnali vanilla creati dall'incrocio: si smontano con lui.
    UPROPERTY(SaveGame, Replicated)
    TArray<TObjectPtr<AFGBuildable>> Fixtures;

    UPROPERTY(Transient)
    FStreetRailGeometry Geometry;

    bool bLightsOn = false;
    bool bSpawnFixturesOnBeginPlay = false;

    friend class AStreetRailJunctionHologram;
};

UCLASS(Blueprintable)
class STREETRAIL_API AStreetRailJunctionHologram : public AFGBuildableHologram
{
    GENERATED_BODY()

public:
    AStreetRailJunctionHologram();
    virtual bool IsValidHitResult(const FHitResult& Hit) const override;
    virtual bool TrySnapToActor(const FHitResult& Hit) override;
    virtual void SetHologramLocationAndRotation(const FHitResult& Hit) override;
    virtual void ScrollRotate(int32 Delta, int32 Step) override;
    virtual void SetupPendingConstructionHologram(AFGHologram* FromHologram) override;
    virtual bool CanNudgeHologram() const override { return false; }
    virtual void SerializeConstructMessage(FArchive& Archive, FNetConstructionID Id) override;
    virtual TArray<FItemAmount> GetCost(bool bIncludeChildren) const override;
    virtual void GetIgnoredClearanceActors(TSet<AActor*>& IgnoredActors) const override;
    virtual void BeginPlay() override;

protected:
    virtual void CheckValidFloor() override;
    virtual void ConfigureActor(AFGBuildable* Building) const override;
    virtual void GetClearanceData(TArray<const FFGClearanceData*>& Data) const override;
    virtual void SetMaterialState(EHologramMaterialState State) override;

private:
    const AStreetRailJunction* GetJunctionDefaults() const;
    void UpdatePreview(bool bForce = false);

    UPROPERTY(Transient)
    FStreetRailGeometry Geometry;

    TArray<FFGClearanceData> Clearance;
    TArray<float> PierGround;
    float GroundClearance = 1.0e7f;
    int32 PortIndex = 0;
    double FreeYaw = 0.0;
    bool bValidPlacement = false;
    FTransform LastPreviewTransform;
};
