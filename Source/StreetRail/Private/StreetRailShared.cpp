#include "StreetRailShared.h"

#include "AbstractInstanceManager.h"
#include "Buildables/FGBuildableFoundation.h"
#include "Buildables/FGBuildable.h"
#include "Buildables/FGBuildableRailroadSignal.h"
#include "Buildables/FGBuildableRailroadSwitchControl.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FGBlueprintFunctionLibrary.h"
#include "FGFactoryColoringTypes.h"
#include "FGGameState.h"
#include "FGRailroadSignalBlock.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FGRecipe.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Volume.h"
#include "Hologram/FGHologram.h"
#include "StreetRailJunction.h"
#include "TimerManager.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY(LogStreetRail);

namespace StreetRail
{
    namespace
    {
        bool IsActorOfClassNamed(const AActor* Actor, const FName ClassName)
        {
            for (const UClass* Class = Actor ? Actor->GetClass() : nullptr; Class; Class = Class->GetSuperClass())
            {
                if (Class->GetFName() == ClassName)
                {
                    return true;
                }
            }
            return false;
        }

        bool SetConnectionArray(AFGBuildableRailroadSignal* Signal, const TCHAR* Name,
            UFGRailroadTrackConnectionComponent* Connection)
        {
            FArrayProperty* Property = FindFProperty<FArrayProperty>(AFGBuildableRailroadSignal::StaticClass(), Name);
            FObjectPropertyBase* Inner = Property ? CastField<FObjectPropertyBase>(Property->Inner) : nullptr;
            if (!Inner)
            {
                UE_LOG(LogStreetRail, Warning, TEXT("Street Rail: proprietà %s del segnale non trovata."), Name);
                return false;
            }
            FScriptArrayHelper Array(Property, Property->ContainerPtrToValuePtr<void>(Signal));
            Array.EmptyValues();
            const int32 Index = Array.AddValue();
            Inner->SetObjectPropertyValue(Array.GetRawPtr(Index), Connection);
            return true;
        }

        const TCHAR* ValidationName(ERailroadBlockValidation Validation)
        {
            switch (Validation)
            {
            case ERailroadBlockValidation::RBV_Valid: return TEXT("RBV_Valid");
            case ERailroadBlockValidation::RBV_NoExitSignals: return TEXT("RBV_NoExitSignals");
            case ERailroadBlockValidation::RBV_ContainsLoop: return TEXT("RBV_ContainsLoop");
            case ERailroadBlockValidation::RBV_ContainsMixedEntrySignals: return TEXT("RBV_ContainsMixedEntrySignals");
            case ERailroadBlockValidation::RBV_ContainsStation: return TEXT("RBV_ContainsStation");
            default: return TEXT("RBV_Unvalidated");
            }
        }
    }

    bool IsBuildingActor(const AActor* Actor)
    {
        static const FName ManagerName(TEXT("AbstractInstanceManager"));
        return Cast<AFGBuildable>(Actor) || IsActorOfClassNamed(Actor, ManagerName);
    }

    bool IsLandscapeActor(const AActor* Actor)
    {
        static const FName LandscapeName(TEXT("LandscapeProxy"));
        return IsActorOfClassNamed(Actor, LandscapeName);
    }

    const AFGBuildableFoundation* GetHitFoundation(const FHitResult& Hit)
    {
        AActor* Actor = Hit.GetActor();
        if (const AFGBuildableFoundation* Foundation = Cast<AFGBuildableFoundation>(Actor))
        {
            return Foundation;
        }
        if (AAbstractInstanceManager* Manager = Cast<AAbstractInstanceManager>(Actor))
        {
            FInstanceHandle Handle;
            if (Manager->ResolveHit(Hit, Handle))
            {
                return Cast<AFGBuildableFoundation>(Handle.GetOwner());
            }
        }
        return nullptr;
    }

    FVector SnapToFoundationGrid(const AFGBuildableFoundation& Foundation, const FVector& Point, double Step)
    {
        const FTransform Transform = Foundation.GetActorTransform();
        FVector Local = Transform.InverseTransformPosition(Point);
        Local.X = FMath::GridSnap(Local.X, Step);
        Local.Y = FMath::GridSnap(Local.Y, Step);
        const FVector Snapped = Transform.TransformPosition(Local);
        return FVector(Snapped.X, Snapped.Y, Point.Z);
    }

    bool GetWorldPorts(const AActor* Actor, TArray<FTransform>& OutPorts, double& OutWidth)
    {
        OutPorts.Reset();
        const TArray<FTransform>* Local = nullptr;
        if (const AStreetRailViaduct* Viaduct = Cast<AStreetRailViaduct>(Actor))
        {
            Local = &Viaduct->GetPorts();
            OutWidth = Viaduct->GetDeckWidth();
        }
        else if (const AStreetRailJunction* Junction = Cast<AStreetRailJunction>(Actor))
        {
            Local = &Junction->GetPorts();
            OutWidth = Junction->GetDeckWidth();
        }
        if (!Local)
        {
            return false;
        }
        for (const FTransform& Port : *Local)
        {
            OutPorts.Add(Port * Actor->GetActorTransform());
        }
        return !OutPorts.IsEmpty();
    }

    namespace
    {
        struct FStreetRailWorldPort
        {
            FTransform Transform;
            double Width = 0.0;
            AActor* Owner = nullptr;
        };

        void GatherStreetRailPorts(UWorld* World, TArray<FStreetRailWorldPort>& Out)
        {
            TArray<FTransform> Ports;
            double Width = 0.0;
            auto AddActor = [&](AActor* Actor)
            {
                if (::IsValid(Actor) && Actor->HasActorBegunPlay() && GetWorldPorts(Actor, Ports, Width))
                {
                    for (const FTransform& Port : Ports)
                    {
                        Out.Add({Port, Width, Actor});
                    }
                }
            };
            for (TActorIterator<AStreetRailViaduct> It(World); It; ++It)
            {
                AddActor(*It);
            }
            for (TActorIterator<AStreetRailJunction> It(World); It; ++It)
            {
                AddActor(*It);
            }
        }

        // Un'estremità è già unita se un altro pezzo ha un'estremità nello stesso punto, rivolta al contrario.
        bool IsStreetRailPortJoined(const TArray<FStreetRailWorldPort>& All, const FStreetRailWorldPort& Port)
        {
            const FVector Location = Port.Transform.GetLocation();
            const FVector Forward = Port.Transform.GetRotation().GetForwardVector();
            for (const FStreetRailWorldPort& Other : All)
            {
                if (Other.Owner != Port.Owner &&
                    FVector::DistSquared(Other.Transform.GetLocation(), Location) < FMath::Square(50.0) &&
                    FVector::DotProduct(Other.Transform.GetRotation().GetForwardVector(), Forward) < -0.9)
                {
                    return true;
                }
            }
            return false;
        }

        // Il pezzo stesso o quello che ci sta sopra (binari, segnali, scambi vanilla).
        bool IsStreetRailAimTarget(const AActor* Actor)
        {
            return Cast<AStreetRailViaduct>(Actor) || Cast<AStreetRailJunction>(Actor) ||
                Cast<AFGBuildableRailroadTrack>(Actor) || Cast<AFGBuildableRailroadSignal>(Actor) ||
                Cast<AFGBuildableRailroadSwitchControl>(Actor);
        }

        bool GetStreetRailAimRay(const AFGHologram& Hologram, const FHitResult& Hit, FVector& Origin, FVector& Direction)
        {
            Origin = Hit.TraceStart;
            Direction = Hit.TraceEnd - Hit.TraceStart;
            if (Direction.SizeSquared() > FMath::Square(100.0))
            {
                return Direction.Normalize();
            }
            if (const APawn* Pawn = Hologram.GetConstructionInstigator())
            {
                if (const AController* Controller = Pawn->GetController())
                {
                    FRotator Rotation;
                    Controller->GetPlayerViewPoint(Origin, Rotation);
                    Direction = Rotation.Vector();
                    return true;
                }
            }
            return false;
        }
    }

    EPortSearch FindPort(const AFGHologram& Hologram, const FHitResult& Hit, double Width, FPortMatch& Result,
        const FVector* Excluded)
    {
        UWorld* World = Hologram.GetWorld();
        if (!World)
        {
            return EPortSearch::None;
        }
        TArray<FStreetRailWorldPort> All;
        GatherStreetRailPorts(World, All);
        if (All.IsEmpty())
        {
            return EPortSearch::None;
        }
        FVector RayOrigin;
        FVector RayDirection;
        const bool bHasRay = GetStreetRailAimRay(Hologram, Hit, RayOrigin, RayDirection);
        const double HitRange = IsStreetRailAimTarget(Hit.GetActor()) ? SnapRange : FreeSnapRange;
        // Lungo la linea di mira valgono solo le estremità prima del punto colpito (o poco oltre).
        const double RayLimit = Hit.bBlockingHit && bHasRay
            ? FVector::DotProduct(Hit.ImpactPoint - RayOrigin, RayDirection) + 300.0
            : 20000.0;

        constexpr double NoScore = TNumericLimits<double>::Max();
        double BestScore[2] = {NoScore, NoScore}; // 0: stessa larghezza, 1: larghezza diversa
        const FStreetRailWorldPort* Best[2] = {nullptr, nullptr};
        for (const FStreetRailWorldPort& Port : All)
        {
            const FVector Location = Port.Transform.GetLocation();
            if (Excluded && FVector::DistSquared(Location, *Excluded) < FMath::Square(100.0))
            {
                continue;
            }
            const int32 Kind = FMath::IsNearlyEqual(Port.Width, Width, 1.0) ? 0 : 1;
            double Score = NoScore;
            if (Hit.bBlockingHit)
            {
                const double Near = FVector::Dist(Location, Hit.ImpactPoint);
                if (Near <= HitRange)
                {
                    Score = Near;
                }
            }
            // Un'estremità dell'altra larghezza blocca solo se si mira proprio lì, non se sta lungo la linea di mira
            // (0.2.3: in mezzo a tanti pezzi singoli e doppi la posa risultava non valida quasi ovunque).
            if (bHasRay && Kind == 0)
            {
                const double Along = FVector::DotProduct(Location - RayOrigin, RayDirection);
                if (Along > 0.0 && Along <= RayLimit)
                {
                    // Un cono stretto (circa 6°): un'estremità vicina ai piedi non ruba la mira a quelle lontane.
                    const double Side = FVector::Dist(Location, RayOrigin + RayDirection * Along);
                    if (Side <= FMath::Clamp(Along * 0.1, 150.0, RaySnapRange))
                    {
                        Score = FMath::Min(Score, Side);
                    }
                }
            }
            if (Score < BestScore[Kind] && !IsStreetRailPortJoined(All, Port))
            {
                BestScore[Kind] = Score;
                Best[Kind] = &Port;
            }
        }
        if (Best[0])
        {
            Result.Port = Best[0]->Transform;
            Result.Owner = Best[0]->Owner;
            return EPortSearch::Found;
        }
        if (Best[1] && BestScore[1] <= WrongWidthRange)
        {
            Result.Port = Best[1]->Transform;
            Result.Owner = Best[1]->Owner;
            return EPortSearch::WrongWidth;
        }
        return EPortSearch::None;
    }

    void CollectRailActors(const AActor* Actor, TSet<AActor*>& Out)
    {
        if (const AStreetRailViaduct* Viaduct = Cast<AStreetRailViaduct>(Actor))
        {
            Out.Add(const_cast<AStreetRailViaduct*>(Viaduct));
            for (AFGBuildableRailroadTrack* Track : Viaduct->GetTracks())
            {
                if (::IsValid(Track))
                {
                    Out.Add(Track);
                }
            }
            for (AFGBuildable* Signal : Viaduct->GetSignals())
            {
                if (::IsValid(Signal))
                {
                    Out.Add(Signal);
                }
            }
        }
        else if (const AStreetRailJunction* Junction = Cast<AStreetRailJunction>(Actor))
        {
            Out.Add(const_cast<AStreetRailJunction*>(Junction));
            for (AFGBuildable* Fixture : Junction->GetFixtures())
            {
                if (::IsValid(Fixture))
                {
                    Out.Add(Fixture);
                }
            }
        }
    }

    bool FirstSolid(const UWorld* World, const FVector& From, const FVector& To, const AActor* Ignored,
        FHitResult& Result, bool bSkipBuildings)
    {
        TArray<FHitResult> Hits;
        const FCollisionQueryParams Params(SCENE_QUERY_STAT(StreetRailGround), false, Ignored);
        World->LineTraceMultiByObjectType(Hits, From, To, FCollisionObjectQueryParams(ECC_WorldStatic), Params);
        bool bFound = false;
        for (const FHitResult& Hit : Hits)
        {
            const UPrimitiveComponent* Component = Hit.GetComponent();
            const AActor* Owner = Hit.GetActor();
            if (Hit.bStartPenetrating || !Component || (Owner && Owner->IsA<AVolume>()) ||
                Component->GetCollisionResponseToChannel(ECC_WorldStatic) != ECR_Block ||
                (bSkipBuildings && IsBuildingActor(Owner)) || (Owner && Owner->IsA<AFGBuildableRailroadTrack>()))
            {
                continue;
            }
            if (!bFound || Hit.Distance < Result.Distance)
            {
                Result = Hit;
                bFound = true;
            }
        }
        return bFound;
    }

    void ApplyMaterials(UMeshComponent& Component, UMaterialInterface* Structure, UMaterialInterface* Trim,
        UMaterialInterface* Led)
    {
        for (const TPair<FName, UMaterialInterface*>& Slot : {
                 TPair<FName, UMaterialInterface*>(TEXT("Structure"), Structure),
                 TPair<FName, UMaterialInterface*>(TEXT("Trim"), Trim),
                 TPair<FName, UMaterialInterface*>(TEXT("Led"), Led)})
        {
            const int32 Index = Slot.Value ? Component.GetMaterialIndex(Slot.Key) : INDEX_NONE;
            if (Index != INDEX_NONE && Component.GetMaterial(Index) != Slot.Value)
            {
                Component.SetMaterial(Index, Slot.Value);
            }
        }
    }

    FName BuiltComponentName(bool bPreview, const TCHAR* Prefix, int32 Index)
    {
        return bPreview ? FName(NAME_None) : FName(*FString::Printf(TEXT("%s_%d"), Prefix, Index));
    }

    void DestroyNamedComponent(UActorComponent* Component)
    {
        if (!Component)
        {
            return;
        }
        Component->Rename(nullptr, nullptr, REN_DontCreateRedirectors | REN_NonTransactional | REN_DoNotDirty);
        Component->DestroyComponent();
    }

    UStaticMeshComponent* AddMesh(AActor& Owner, FStreetRailGeometry& Parts, int32& Index, UStaticMesh* Mesh,
        bool bPreview, const FTransform& Transform)
    {
        if (Index == Parts.Meshes.Num())
        {
            UStaticMeshComponent* Component = NewObject<UStaticMeshComponent>(&Owner,
                BuiltComponentName(bPreview, TEXT("StreetRailMesh"), Index));
            if (!bPreview)
            {
                Component->SetNetAddressable();
            }
            Owner.AddInstanceComponent(Component);
            Component->SetupAttachment(Owner.GetRootComponent());
            Component->SetMobility(EComponentMobility::Movable);
            Component->SetGenerateOverlapEvents(false);
            Component->SetCollisionProfileName(bPreview ? TEXT("NoCollision") : TEXT("BlockAll"));
            Component->SetRenderCustomDepth(bPreview);
            Parts.Meshes.Add(Component);
        }
        UStaticMeshComponent* Component = Parts.Meshes[Index++];
        if (Component->GetStaticMesh() != Mesh)
        {
            Component->SetStaticMesh(Mesh);
        }
        Component->SetRelativeTransform(Transform);
        // Pezzi molto allungati fuori dal campo di distanza (lezione della 0.4.1 di Street 32: quadrati scuri).
        const FVector Scale = Transform.GetScale3D().GetAbs();
        Component->SetAffectDistanceFieldLighting(Scale.GetMax() <= 2.0 * Scale.GetMin());
        if (!Component->IsRegistered())
        {
            Component->RegisterComponent();
        }
        return Component;
    }

    void AddLampLight(AActor& Owner, FStreetRailGeometry& Parts, int32& Index, const FVector& Position)
    {
        if (Owner.GetNetMode() == NM_DedicatedServer)
        {
            return;
        }
        if (Index == Parts.Lights.Num())
        {
            UPointLightComponent* Light = NewObject<UPointLightComponent>(&Owner);
            Owner.AddInstanceComponent(Light);
            Light->SetupAttachment(Owner.GetRootComponent());
            Light->SetMobility(EComponentMobility::Movable);
            Light->SetIntensity(7000.0f);
            Light->SetAttenuationRadius(2200.0f);
            Light->SetVisibility(false);
            Light->SetLightColor(FLinearColor(1.0, 0.88, 0.72));
            Light->SetCastShadows(false);
            Parts.Lights.Add(Light);
        }
        UPointLightComponent* Light = Parts.Lights[Index++];
        Light->SetRelativeLocation(Position);
        if (!Light->IsRegistered())
        {
            Light->RegisterComponent();
        }
    }

    namespace
    {
        constexpr double LampOverTrains = 850.0;    // i treni arrivano a 7,2 m sopra il binario
        constexpr double LampFromCurb = 52.0;       // dal piede vecchio (15 cm dal bordo) al palo, oltre il cordolo
        constexpr double CurbHeight = 18.0;

        struct FStreetRailLampShape
        {
            FVector Arm = FVector::ZeroVector;      // direzione del braccio nella mesh; zero se la mesh è simmetrica
            double Reach = 0.0;                     // dal palo alla punta del braccio
            double Top = 620.0;
            double Bottom = 0.0;
        };

        FStreetRailLampShape MeasureStreetRailLamp(const UStaticMesh& Mesh)
        {
            FStreetRailLampShape Shape;
            const FBoxSphereBounds Bounds = Mesh.GetBounds();
            const FVector Min = Bounds.Origin - Bounds.BoxExtent;
            const FVector Max = Bounds.Origin + Bounds.BoxExtent;
            Shape.Top = Max.Z;
            Shape.Bottom = Min.Z;
            const double X = Bounds.Origin.X;
            const double Y = Bounds.Origin.Y;
            if (FMath::Max(FMath::Abs(X), FMath::Abs(Y)) >= 30.0)
            {
                if (FMath::Abs(X) >= FMath::Abs(Y))
                {
                    Shape.Arm = FVector(X > 0.0 ? 1.0 : -1.0, 0.0, 0.0);
                    Shape.Reach = X > 0.0 ? Max.X : -Min.X;
                }
                else
                {
                    Shape.Arm = FVector(0.0, Y > 0.0 ? 1.0 : -1.0, 0.0);
                    Shape.Reach = Y > 0.0 ? Max.Y : -Min.Y;
                }
            }
            return Shape;
        }
    }

    FTransform PlaceLamp(const UStaticMesh* Mesh, const FTransform& EdgePoint, FVector& OutLight)
    {
        if (!Mesh)
        {
            OutLight = EdgePoint.TransformPosition(FVector(0.0, -145.0, 620.0));
            return EdgePoint;
        }
        const FStreetRailLampShape Shape = MeasureStreetRailLamp(*Mesh);
        static bool bLogged = false;
        if (!bLogged)
        {
            bLogged = true;
            UE_LOG(LogStreetRail, Log, TEXT("Street Rail: lampione %s alto %.0f cm (base %.0f), braccio %s lungo %.0f cm."),
                *Mesh->GetName(), Shape.Top, Shape.Bottom, *Shape.Arm.ToCompactString(), Shape.Reach);
        }
        const double EdgeYaw = EdgePoint.Rotator().Yaw;
        const FVector Inward = FRotator(0.0, EdgeYaw, 0.0).RotateVector(FVector(0.0, -1.0, 0.0));
        const FVector Along = FRotator(0.0, EdgeYaw, 0.0).RotateVector(FVector(1.0, 0.0, 0.0));
        // Il palo scende dal cordolo sull'impalcato, dentro il parapetto.
        const FVector Foot = EdgePoint.GetLocation() + Inward * LampFromCurb - FVector(0.0, 0.0, CurbHeight + Shape.Bottom);
        FRotator Rotation(0.0, EdgeYaw, 0.0);
        OutLight = Foot + FVector(0.0, 0.0, Shape.Top - 60.0);
        if (!Shape.Arm.IsZero())
        {
            const FVector Wanted = Shape.Top >= LampOverTrains ? Inward : Along;
            Rotation = FRotator(0.0, FMath::UnwindDegrees(Wanted.Rotation().Yaw - Shape.Arm.Rotation().Yaw), 0.0);
            OutLight += Wanted * FMath::Max(0.0, Shape.Reach - 50.0);
        }
        return FTransform(Rotation, Foot);
    }

    void ApplyLampLook(UMeshComponent& Component, const AFGBuildable& Owner, bool bLightsOn)
    {
        FFactoryCustomizationData Data = Owner.GetCustomizationData_Native();
        if (!Data.IsInitialized())
        {
            if (AFGGameState* GameState = Owner.GetWorld() ? Owner.GetWorld()->GetGameState<AFGGameState>() : nullptr)
            {
                Data.Initialize(GameState);
            }
        }
        if (Data.IsInitialized())
        {
            Data.HasPower = bLightsOn ? 1 : 0;
            Data.UpdateHasPowerData();
            UFGBlueprintFunctionLibrary::ApplyCustomizationPrimitiveDataToComponent(&Component, Data);
        }
        // L'indice "ha corrente" dei materiali del gioco accende la lampada: solo di notte.
        Component.SetCustomPrimitiveDataFloat(static_cast<int32>(BuildableColorConstants::EColorDataIndices::CDI_HasPower), bLightsOn ? 1.0f : 0.0f);
    }

    void TrimMeshes(FStreetRailGeometry& Parts, int32 MeshCount, int32 LightCount)
    {
        while (Parts.Meshes.Num() > MeshCount)
        {
            DestroyNamedComponent(Parts.Meshes.Pop());
        }
        while (Parts.Lights.Num() > LightCount)
        {
            Parts.Lights.Pop()->DestroyComponent();
        }
    }

    UFGRailroadTrackConnectionComponent* FindFreeTrackEnd(UWorld* World, const FVector& Location, const FVector& Normal,
        const TArray<AFGBuildableRailroadTrack*>& Ignored)
    {
        for (TActorIterator<AFGBuildableRailroadTrack> It(World); It; ++It)
        {
            AFGBuildableRailroadTrack* Other = *It;
            if (!::IsValid(Other) || !Other->HasActorBegunPlay() || Ignored.Contains(Other))
            {
                continue;
            }
            for (int32 Side = 0; Side < 2; ++Side)
            {
                UFGRailroadTrackConnectionComponent* Candidate = Other->GetConnection(Side);
                if (Candidate && !Candidate->IsConnected() &&
                    FVector::Dist(Candidate->GetConnectorLocation(), Location) < TrackLinkTolerance &&
                    FVector::DotProduct(Candidate->GetConnectorNormal(), Normal) < -0.95)
                {
                    return Candidate;
                }
            }
        }
        return nullptr;
    }

    AFGBuildableRailroadSignal* SpawnSignal(UWorld* World, TSubclassOf<AFGBuildableRailroadSignal> Class,
        TSubclassOf<UFGRecipe> Recipe, UFGRailroadTrackConnectionComponent* Guarded,
        UFGRailroadTrackConnectionComponent* Observed)
    {
        if (!World || !Class || !Guarded || !Observed)
        {
            return nullptr;
        }
        // Come un segnale posato a mano: l'attore al giunto, rivolto nel verso dei treni (la normale dell'estremità
        // sorvegliata), il palo sulla destra (componente del Blueprint a 4,5 m); i blocchi li ricalcola il gioco.
        const FVector Direction = Guarded->GetConnectorNormal();
        const FTransform Transform(FRotator(0.0, Direction.Rotation().Yaw, 0.0), Guarded->GetConnectorLocation());
        AFGBuildableRailroadSignal* Signal = World->SpawnActorDeferred<AFGBuildableRailroadSignal>(Class, Transform,
            nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
        if (!Signal)
        {
            return nullptr;
        }
        if (Recipe)
        {
            Signal->SetBuiltWithRecipe(Recipe);
        }
        const bool bGuarded = SetConnectionArray(Signal, TEXT("mGuardedConnections"), Guarded);
        const bool bObserved = SetConnectionArray(Signal, TEXT("mObservedConnections"), Observed);
        if (FBoolProperty* LeftHanded = FindFProperty<FBoolProperty>(AFGBuildableRailroadSignal::StaticClass(),
                TEXT("mIsLeftHanded")))
        {
            LeftHanded->SetPropertyValue_InContainer(Signal, false);
        }
        if (bGuarded && bObserved)
        {
            Guarded->SetFacingSignal(Signal);
            Observed->SetTrailingSignal(Signal);
        }
        Signal->FinishSpawning(Transform);
        return Signal;
    }

    void SpawnSwitchControls(UWorld* World, TSubclassOf<AFGBuildableRailroadSwitchControl> Class,
        TSubclassOf<UFGRecipe> Recipe, const TArray<AFGBuildableRailroadTrack*>& Tracks,
        TArray<TObjectPtr<AFGBuildable>>& Out)
    {
        if (!World || !Class)
        {
            return;
        }
        for (AFGBuildableRailroadTrack* Track : Tracks)
        {
            for (int32 Side = 0; Side < 2 && ::IsValid(Track); ++Side)
            {
                UFGRailroadTrackConnectionComponent* Connection = Track->GetConnection(Side);
                if (!Connection || Connection->GetConnections().Num() < 2 || Connection->GetSwitchControl())
                {
                    continue;
                }
                // Come gli scambi del gioco e di AutoLink: la leva all'estremità con più collegamenti, rivolta verso
                // i rami (la mesh del Blueprint sta 2 m indietro e 3,9 m a destra).
                const FTransform Transform(FRotator(0.0, Connection->GetConnectorNormal().Rotation().Yaw, 0.0),
                    Connection->GetConnectorLocation());
                AFGBuildableRailroadSwitchControl* Control = World->SpawnActorDeferred<AFGBuildableRailroadSwitchControl>(
                    Class, Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
                if (!Control)
                {
                    continue;
                }
                if (Recipe)
                {
                    Control->SetBuiltWithRecipe(Recipe);
                }
                Control->AddControlledConnection(Connection);
                Connection->SetSwitchControl(Control);
                Control->FinishSpawning(Transform);
                Out.Add(Control);
            }
        }
    }

    void LogSignalsLater(AActor& Owner, const TArray<AFGBuildableRailroadSignal*>& Spawned)
    {
        if (Spawned.IsEmpty())
        {
            return;
        }
        TArray<TWeakObjectPtr<AFGBuildableRailroadSignal>> Signals;
        for (AFGBuildableRailroadSignal* Signal : Spawned)
        {
            Signals.Add(Signal);
        }
        FTimerHandle Handle;
        const FString OwnerName = Owner.GetName();
        Owner.GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(&Owner, [Signals, OwnerName]()
        {
            int32 Valid = 0;
            for (const TWeakObjectPtr<AFGBuildableRailroadSignal>& Weak : Signals)
            {
                const AFGBuildableRailroadSignal* Signal = Weak.Get();
                if (!Signal)
                {
                    continue;
                }
                const ERailroadBlockValidation Validation = Signal->GetBlockValidation();
                Valid += Validation == ERailroadBlockValidation::RBV_Valid ? 1 : 0;
                const FVector Location = Signal->GetActorLocation();
                UE_LOG(LogStreetRail, Log, TEXT("Street Rail: segnale %s %s a (%.0f, %.0f, %.0f) yaw %.0f: %s, aspetto %d"),
                    Signal->IsPathSignal() ? TEXT("di percorso") : TEXT("di blocco"), *Signal->GetName(),
                    Location.X, Location.Y, Location.Z, Signal->GetActorRotation().Yaw,
                    ValidationName(Validation), int32(Signal->GetAspect()));
            }
            UE_LOG(LogStreetRail, Log, TEXT("Street Rail: %s, %d segnali su %d validi."), *OwnerName, Valid, Signals.Num());
        }), 5.0f, false);
    }

    void AddRecipeCost(const UObject* Context, TSubclassOf<UFGRecipe> Recipe, int32 Count, TArray<FItemAmount>& Cost)
    {
        if (!Recipe || Count <= 0)
        {
            return;
        }
        for (const FItemAmount& Ingredient : UFGRecipe::GetIngredients(Context, Recipe))
        {
            FItemAmount* Existing = Cost.FindByPredicate([&](const FItemAmount& Item)
            {
                return Item.ItemClass == Ingredient.ItemClass;
            });
            if (Existing)
            {
                Existing->Amount += Ingredient.Amount * Count;
            }
            else
            {
                Cost.Emplace(Ingredient.ItemClass, Ingredient.Amount * Count);
            }
        }
    }
}
