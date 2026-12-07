#pragma once

#include "Buildables/FGBuildable.h"
#include "Hologram/FGBuildableHologram.h"
#include "StreetRailViaduct.generated.h"

class AFGBuildableRailroadSignal;
class AFGBuildableRailroadTrack;
class UMaterialInterface;
class UMeshComponent;
class UPointLightComponent;
class USplineMeshComponent;
class UStaticMesh;
class UStaticMeshComponent;

// Pezzi creati dal percorso: soletta (pezzi da 16 m), cassone ad altezza variabile, piloni a Y, lampioni,
// e nell'ologramma l'anteprima dei binari. Si ricreano dal percorso salvato a ogni caricamento.
USTRUCT()
struct FStreetRailGeometry
{
    GENERATED_BODY()

    UPROPERTY(Transient)
    TArray<TObjectPtr<USplineMeshComponent>> DeckPieces;

    UPROPERTY(Transient)
    TArray<TObjectPtr<USplineMeshComponent>> BoxPieces;

    UPROPERTY(Transient)
    TArray<TObjectPtr<USplineMeshComponent>> TrackPieces;

    UPROPERTY(Transient)
    TArray<TObjectPtr<UStaticMeshComponent>> Meshes;

    UPROPERTY(Transient)
    TArray<TObjectPtr<UPointLightComponent>> Lights;
};

// Tracciato nel sistema locale del viadotto: parte dall'origine verso +X, arriva in End con direzione EndYaw.
// Curva di Hermite con le estremità in piano (come Street 32), sul piano di posa dei binari.
USTRUCT()
struct FStreetRailRoute
{
    GENERATED_BODY()

    UPROPERTY(SaveGame)
    FVector End = FVector::ZeroVector;

    UPROPERTY(SaveGame)
    float EndYaw = 0.0f;

    // Quota locale del terreno sotto ogni pilone, misurata dall'ologramma al momento della posa.
    UPROPERTY(SaveGame)
    TArray<float> PierGround;

    // Quota locale di ciò che sta sotto l'impalcato ogni 2,5 m (terreno, fondazioni): il cassone si accorcia per
    // non uscire sotto le fondazioni. Vuoto nei viadotti della 0.1.0: si misura al caricamento.
    UPROPERTY(SaveGame)
    TArray<float> DeckGround;

    bool IsValid() const;
    FVector Position(double Alpha) const;
    FVector Tangent(double Alpha) const;
    void MakeClearance(TArray<FFGClearanceData>& Data, double Width) const;
};

UCLASS(Blueprintable)
class STREETRAIL_API AStreetRailViaduct : public AFGBuildable
{
    GENERATED_BODY()

public:
    AStreetRailViaduct();

    void SetRoute(const FStreetRailRoute& NewRoute);
    const FStreetRailRoute& GetRoute() const { return Route; }
    const TArray<FTransform>& GetPorts() const { return RoutePorts; }
    double GetDeckWidth() const { return DeckWidth; }

    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void PostLoadGame_Implementation(int32 SaveVersion, int32 GameVersion) override;
    virtual void PostSerializedFromBlueprint(bool isBlueprintWorld = false) override;
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& Props) const override;
    virtual void GetClearanceData_Implementation(TArray<FFGClearanceData>& Data) const override;
    virtual void GetChildDismantleActors_Implementation(TArray<AActor*>& Out) const override;
    virtual int32 GetDismantleRefundReturnsMultiplier() const override;
    virtual bool ManagedByLightweightBuildableSubsystem() const override { return false; }

    // Crea pezzi, piloni e lampioni su TargetActor (il viadotto o il suo ologramma).
    void UpdateGeometry(AActor& TargetActor, const FStreetRailRoute& CurrentRoute, bool bPreview,
        FStreetRailGeometry& Parts) const;
    // Misura il terreno sotto piloni e impalcato partendo da Origin (l'ologramma o il viadotto, che viene escluso).
    void MeasureGround(const AActor& Origin, FStreetRailRoute& CurrentRoute) const;
    // Binari del viadotto (asse di ognuno, cm dal centro).
    const TArray<float>& GetTrackOffsets() const { return TrackOffsets; }
    const TArray<TObjectPtr<AFGBuildableRailroadTrack>>& GetTracks() const { return Tracks; }
    const TArray<TObjectPtr<AFGBuildable>>& GetSignals() const { return Signals; }
    // Segnali di blocco che il viadotto mette ai giunti interni (solo sul doppio binario, uno per binario).
    int32 GetSignalCount(const FStreetRailRoute& CurrentRoute) const;
    TSubclassOf<UFGRecipe> GetBlockSignalRecipe() const { return BlockSignalRecipe; }

protected:
    // Larghezza dell'impalcato (cm): 1200 per il binario singolo, 2000 per il doppio.
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    float DeckWidth = 1200.0f;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TArray<float> TrackOffsets;

    // Soletta con sbalzi, cordoli, canalina, parapetto in vetro e striscia LED (pezzo da 16 m).
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> DeckMesh;

    // Cassone sotto la soletta, alto 1 m nella mesh: si allunga in verticale per l'altezza variabile.
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> BoxMesh;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> PierTrunkMesh;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> PierArmMesh;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> PierFootMesh;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UStaticMesh> LampMesh;

    // Tinta chiara o scura: materiali che sostituiscono gli slot Structure e Trim delle mesh.
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UMaterialInterface> StructureMaterial;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UMaterialInterface> TrimMaterial;

    // Slot Led di lampioni e striscia sotto il bordo: acceso di notte, spento di giorno.
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UMaterialInterface> LedOnMaterial;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TObjectPtr<UMaterialInterface> LedOffMaterial;

    // Binario vanilla (Build_RailroadTrack) e la sua ricetta, per i rimborsi allo smontaggio.
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<AFGBuildableRailroadTrack> TrackClass;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<UFGRecipe> TrackRecipe;

    // Segnale di blocco vanilla e la sua ricetta (il costo si aggiunge a quello del viadotto).
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<AFGBuildableRailroadSignal> BlockSignalClass;

    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TSubclassOf<UFGRecipe> BlockSignalRecipe;

private:
    UFUNCTION()
    void RebuildRoute();

    UFUNCTION()
    void OnDayStateChanged(bool bIsDay);

    void SpawnTracks();
    void SpawnSignals();
    void ApplyMaterials(UMeshComponent& Component) const;
    void RemeasureGround();

    UPROPERTY(SaveGame, ReplicatedUsing=RebuildRoute)
    FStreetRailRoute Route;

    // Binari vanilla creati dal viadotto alla costruzione: si smontano con lui.
    UPROPERTY(SaveGame, Replicated)
    TArray<TObjectPtr<AFGBuildableRailroadTrack>> Tracks;

    // Segnali vanilla messi dal viadotto: si smontano con lui.
    UPROPERTY(SaveGame, Replicated)
    TArray<TObjectPtr<AFGBuildable>> Signals;

    UPROPERTY(Transient)
    FStreetRailGeometry Geometry;

    TArray<FTransform> RoutePorts;
    bool bLightsOn = false;

    // Impostato dall'ologramma sul server (ConfigureActor): solo un viadotto appena costruito crea i binari,
    // non uno caricato da un salvataggio.
    bool bSpawnTracksOnBeginPlay = false;

    friend class AStreetRailHologram;
};

UCLASS(Blueprintable)
class STREETRAIL_API AStreetRailHologram : public AFGBuildableHologram
{
    GENERATED_BODY()

public:
    AStreetRailHologram();
    virtual bool IsValidHitResult(const FHitResult& Hit) const override;
    virtual void OnInvalidHitResult() override;
    virtual bool TrySnapToActor(const FHitResult& Hit) override;
    virtual void SetHologramLocationAndRotation(const FHitResult& Hit) override;
    virtual void ScrollRotate(int32 Delta, int32 Step) override;
    virtual bool DoMultiStepPlacement(bool IsRelease) override;
    virtual bool HandleReset() override;
    virtual bool IsChanged() const override;
    virtual void SetupPendingConstructionHologram(AFGHologram* FromHologram) override;
    virtual bool CanNudgeHologram() const override { return false; }
    virtual float GetBuildGunRangeOverride_Implementation() const override;
    virtual void SerializeConstructMessage(FArchive& Archive, FNetConstructionID Id) override;
    virtual int32 GetBaseCostMultiplier() const override;
    virtual TArray<FItemAmount> GetCost(bool bIncludeChildren) const override;
    virtual void GetIgnoredClearanceActors(TSet<AActor*>& IgnoredActors) const override;

protected:
    virtual void CheckValidFloor() override;
    virtual void ConfigureActor(AFGBuildable* Building) const override;
    virtual void GetClearanceData(TArray<const FFGClearanceData*>& Data) const override;
    virtual void SetMaterialState(EHologramMaterialState State) override;

private:
    void UpdateRoute(const FVector& End, double WorldYaw);
    void AimEnd(const FVector& End);
    double ExitYawFor(const FVector& End) const;
    bool IsRouteValidTo(const FVector& End) const;
    FVector ReachableEnd(const FVector& Ground) const;
    bool GetPlayerView(FVector& Origin, FRotator& Rotation) const;
    double RaiseHeightFromView(const FHitResult& Hit, const FVector& RaiseAnchor) const;
    void UpdateRaise(const FHitResult& Hit);
    void ResetPlacement();
    void UpdatePreview();
    void RefreshStartPreview();
    void UpdateTrackPreview();
    const AStreetRailViaduct* GetViaductDefaults() const;

    UPROPERTY(Transient)
    FStreetRailGeometry Geometry;

    // Viadotto o incrocio agganciato alla partenza: i suoi binari non contano per l'ingombro al giunto.
    UPROPERTY(Transient)
    TObjectPtr<AFGBuildable> StartAnchor;

    TArray<FFGClearanceData> RouteClearance;
    FStreetRailRoute Route;
    double ExitYawOffset = 0.0;
    bool bStartLocked = false;
    bool bValidStart = false;
    double FreeStartYaw = 0.0;
    FTransform LastPreviewTransform;

    // Passi con l'altezza (come Street 32): punti cliccati, altezza sopra il punto (0-300 m), orientamento.
    bool bRaisingStart = false;
    bool bRaisingEnd = false;
    bool bStartWasFree = false;
    bool bHasEndGround = false;
    bool bPlacementDone = false;
    FVector StartGround = FVector::ZeroVector;
    FVector EndGround = FVector::ZeroVector;
    double RaiseHeight = 0.0;
    double RaiseBaseYaw = 0.0;
    bool bRaiseFrozen = false;
    FVector RaiseFrozenOrigin = FVector::ZeroVector;
    FRotator RaiseFrozenView = FRotator::ZeroRotator;
};
