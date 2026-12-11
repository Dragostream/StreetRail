#pragma once

#include "CoreMinimal.h"
#include "ItemAmount.h"
#include "StreetRailViaduct.h"

class AFGBuildable;
class AFGHologram;
class AFGBuildableRailroadSignal;
class AFGBuildableRailroadSwitchControl;
class AFGBuildableRailroadTrack;
class UFGRailroadTrackConnectionComponent;
class UFGRecipe;
class UMaterialInterface;
class UMeshComponent;
class UStaticMesh;
class UStaticMeshComponent;
class AFGBuildableFoundation;
struct FHitResult;

DECLARE_LOG_CATEGORY_EXTERN(LogStreetRail, Log, All);

// Parti comuni a viadotti e incroci: porte, binari, segnali e scambi vanilla, mesh e luci aggiunte da codice.
namespace StreetRail
{
    constexpr double SnapRange = 2000.0;            // mirando al pezzo stesso o ai suoi binari, segnali e scambi
    constexpr double FreeSnapRange = 600.0;         // mirando ad altro (terreno, rocce, fondazioni)
    constexpr double RaySnapRange = 600.0;          // distanza dell'estremità dalla linea di mira
    constexpr double WrongWidthRange = 250.0;      // solo mirando entro 2,5 m da una estremita di altra larghezza
    constexpr double FoundationGrid = 100.0;        // passo della griglia sulle fondazioni (dal centro del blocco)
    constexpr double StraightSnapDegrees = 2.5;     // arrivo entro 2,5° dalla dritta: dritto
    constexpr double TrackLinkTolerance = 60.0;     // estremità di binario esterne a meno di 60 cm: si collegano
    constexpr double SlabDepth = 62.0;              // soletta e sbalzi; sotto c'è il cassone
    constexpr double PierIntoDeck = 30.0;
    constexpr double PierMinimumColumn = 100.0;
    constexpr double PierFootSink = 100.0;
    constexpr float NoGround = -1.0e7f;

    enum class EPortSearch : uint8
    {
        None,
        Found,
        WrongWidth, // estremità di un'altra larghezza (singolo contro doppio)
    };

    // Estremità agganciabili di un viadotto o di un incrocio, nel mondo e rivolte verso l'esterno.
    bool GetWorldPorts(const AActor* Actor, TArray<FTransform>& OutPorts, double& OutWidth);

    struct FPortMatch
    {
        FTransform Port;
        AActor* Owner = nullptr; // il viadotto o l'incrocio a cui appartiene l'estremità
    };
    // Estremità libera di un viadotto o incrocio a cui agganciarsi, cercata fra tutti i pezzi Street Rail:
    // vicino al punto colpito (anche se si colpisce un binario, un segnale o il terreno) o lungo la linea di mira
    // (anche se oltre l'estremità c'è il vuoto). Salta le estremità già unite a un altro pezzo ed Excluded.
    EPortSearch FindPort(const AFGHologram& Hologram, const FHitResult& Hit, double Width, FPortMatch& Result,
        const FVector* Excluded = nullptr);
    // Il viadotto o l'incrocio con i suoi binari, segnali e scambi (non contano per l'ingombro al giunto).
    void CollectRailActors(const AActor* Actor, TSet<AActor*>& Out);

    bool IsBuildingActor(const AActor* Actor);
    bool IsLandscapeActor(const AActor* Actor);

    // Fondazione colpita dalla mira (anche se il gioco la disegna come istanza astratta), o nullptr.
    const AFGBuildableFoundation* GetHitFoundation(const FHitResult& Hit);
    // Punto portato sulla griglia della fondazione (passo in cm, dal centro del blocco), alla quota del punto.
    FVector SnapToFoundationGrid(const AFGBuildableFoundation& Foundation, const FVector& Point, double Step);
    // Prima superficie solida tra From e To: salta Ignored, i volumi, i binari e (a richiesta) le costruzioni.
    bool FirstSolid(const UWorld* World, const FVector& From, const FVector& To, const AActor* Ignored,
        FHitResult& Result, bool bSkipBuildings = false);

    void ApplyMaterials(UMeshComponent& Component, UMaterialInterface* Structure, UMaterialInterface* Trim,
        UMaterialInterface* Led);
    UStaticMeshComponent* AddMesh(AActor& Owner, FStreetRailGeometry& Parts, int32& Index, UStaticMesh* Mesh,
        bool bPreview, const FTransform& Transform);
    // Nome fisso (Prefisso_Indice) dei pezzi costruiti, uguale su server e client: così si possono rendere
    // indirizzabili in rete e chi ci cammina sopra in multiplayer non viene più corretto all'indietro (0.2.4,
    // come FGSplineMeshGenerationLibrary del gioco). Gli ologrammi restano senza nome.
    FName BuiltComponentName(bool bPreview, const TCHAR* Prefix, int32 Index);
    // Prima di distruggere un pezzo con nome fisso si libera il nome, per poterlo ricreare subito.
    void DestroyNamedComponent(UActorComponent* Component);
    void AddLampLight(AActor& Owner, FStreetRailGeometry& Parts, int32& Index, const FVector& Position);
    // Lampione del gioco (Street Light) al posto di quello vecchio: EdgePoint è il piede vecchio sul cordolo, con
    // -Y locale verso i binari. La forma (altezza, braccio) si legge dai limiti della mesh: se la lampada passa
    // sopra i treni il braccio va verso i binari, altrimenti lungo il tracciato. OutLight: dove mettere la luce.
    FTransform PlaceLamp(const UStaticMesh* Mesh, const FTransform& EdgePoint, FVector& OutLight);
    // Colori del gioco (quelli della costruzione) e lampada accesa solo di notte, come un lampione alimentato.
    void ApplyLampLook(UMeshComponent& Component, const AFGBuildable& Owner, bool bLightsOn);
    void TrimMeshes(FStreetRailGeometry& Parts, int32 MeshCount, int32 LightCount);

    // Estremità libera (senza collegamenti) di un altro binario nel punto Location, rivolta verso Normal.
    UFGRailroadTrackConnectionComponent* FindFreeTrackEnd(UWorld* World, const FVector& Location, const FVector& Normal,
        const TArray<AFGBuildableRailroadTrack*>& Ignored);

    // Segnale vanilla al giunto tra Guarded (fine del binario da cui arrivano i treni) e Observed (inizio del
    // successivo), sul lato destro: l'attore sta al giunto rivolto come i treni, il palo 4,5 m a destra (Blueprint).
    AFGBuildableRailroadSignal* SpawnSignal(UWorld* World, TSubclassOf<AFGBuildableRailroadSignal> Class,
        TSubclassOf<UFGRecipe> Recipe, UFGRailroadTrackConnectionComponent* Guarded,
        UFGRailroadTrackConnectionComponent* Observed);
    // Leve degli scambi vanilla su ogni estremità con più di un collegamento.
    void SpawnSwitchControls(UWorld* World, TSubclassOf<AFGBuildableRailroadSwitchControl> Class,
        TSubclassOf<UFGRecipe> Recipe, const TArray<AFGBuildableRailroadTrack*>& Tracks, TArray<TObjectPtr<AFGBuildable>>& Out);
    // Dopo qualche secondo scrive nel log la verifica dei blocchi dei segnali (RBV_Valid se tutto è a posto).
    void LogSignalsLater(AActor& Owner, const TArray<AFGBuildableRailroadSignal*>& Spawned);
    // Costo di Count segnali (la ricetta vanilla) aggiunto a Cost.
    void AddRecipeCost(const UObject* Context, TSubclassOf<UFGRecipe> Recipe, int32 Count, TArray<FItemAmount>& Cost);
}
