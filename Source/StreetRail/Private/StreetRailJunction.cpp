#include "StreetRailJunction.h"

#include "StreetRailShared.h"

#include "Buildables/FGBuildableFoundation.h"
#include "Buildables/FGBuildableRailroadSignal.h"
#include "Buildables/FGBuildableRailroadSwitchControl.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "FGConstructDisqualifier.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FGTimeSubsystem.h"
#include "Net/UnrealNetwork.h"
#include "TimerManager.h"

using namespace StreetRail;

namespace
{
    constexpr double JunctionBoxDepth = 200.0;      // come le estremità dei viadotti (metà campata)
    constexpr double JunctionPierHalf = 170.0;      // mezza larghezza della colonna sotto l'incrocio
    constexpr double JunctionTraceLift = 100.0;
    constexpr double JunctionMaximumDrop = 60000.0;
    constexpr double JointTolerance = 5.0;          // estremità dei binari interni che coincidono
    constexpr double JunctionRemeasureDelay = 6.0;
    constexpr int32 JunctionPierValues = 64;

    void SanitizeJunctionGround(TArray<float>& Values)
    {
        if (Values.Num() > JunctionPierValues)
        {
            Values.SetNum(JunctionPierValues);
        }
        for (float& Value : Values)
        {
            Value = FMath::IsFinite(Value) ? FMath::Clamp(Value, NoGround, 100000.0f) : NoGround;
        }
    }

    float SanitizeClearance(float Value)
    {
        return FMath::IsFinite(Value) ? FMath::Clamp(Value, 0.0f, 1.0e7f) : 1.0e7f;
    }

    struct FPathEnd
    {
        FVector Location;
        FVector Normal;     // verso l'esterno del binario
    };

    FPathEnd PathEnd(const FStreetRailTrackPath& Path, int32 End, const FTransform& Transform)
    {
        const int32 Index = End == 0 ? 0 : Path.Points.Num() - 1;
        const FVector Tangent = Transform.TransformVector(Path.Tangents[Index]).GetSafeNormal();
        return {Transform.TransformPosition(Path.Points[Index]), End == 0 ? -Tangent : Tangent};
    }

    bool PathIsUsable(const FStreetRailTrackPath& Path)
    {
        return Path.Points.Num() >= 2 && Path.Points.Num() == Path.Tangents.Num();
    }
}

// --------------------------------------------------------------------------------------------- incrocio

AStreetRailJunction::AStreetRailJunction()
{
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("JunctionRoot")));
    PrimaryActorTick.bCanEverTick = false;
    mHologramClass = AStreetRailJunctionHologram::StaticClass();
    mSkipBuildEffect = true;
    mAllowColoring = false;
    mAllowPatterning = false;
    mShouldApplyCustomizationData = false;
    mIsConsideredForBaseWeightValue = 0.0f;
    bReplicates = true;
}

void AStreetRailJunction::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(AStreetRailJunction, PierGround);
    DOREPLIFETIME(AStreetRailJunction, GroundClearance);
    DOREPLIFETIME(AStreetRailJunction, Fixtures);
}

int32 AStreetRailJunction::GetPathSignalCount() const
{
    int32 Count = 0;
    for (const FStreetRailSignalSpec& Spec : Signals)
    {
        Count += Spec.bPathSignal ? 1 : 0;
    }
    return Count;
}

bool AStreetRailJunction::ShowsBox(float Clearance)
{
    return Clearance >= JunctionBoxDepth - 1.0f;
}

void AStreetRailJunction::BeginPlay()
{
    Super::BeginPlay();
    if (GetNetMode() != NM_DedicatedServer)
    {
        if (AFGTimeOfDaySubsystem* Time = AFGTimeOfDaySubsystem::Get(this))
        {
            bLightsOn = Time->IsNight();
            Time->mOnDayStateDelegate.AddUniqueDynamic(this, &AStreetRailJunction::OnDayStateChanged);
        }
    }
    RebuildVisuals();
    if (bSpawnFixturesOnBeginPlay && HasAuthority())
    {
        bSpawnFixturesOnBeginPlay = false;
        GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this]() { SpawnFixtures(); }));
    }
}

void AStreetRailJunction::EndPlay(const EEndPlayReason::Type Reason)
{
    if (GetNetMode() != NM_DedicatedServer)
    {
        if (AFGTimeOfDaySubsystem* Time = AFGTimeOfDaySubsystem::Get(this))
        {
            Time->mOnDayStateDelegate.RemoveDynamic(this, &AStreetRailJunction::OnDayStateChanged);
        }
    }
    Super::EndPlay(Reason);
}

void AStreetRailJunction::OnDayStateChanged(bool bIsDay)
{
    bLightsOn = !bIsDay;
    for (UPointLightComponent* Light : Geometry.Lights)
    {
        Light->SetVisibility(bLightsOn);
    }
    for (UStaticMeshComponent* Component : Geometry.Meshes)
    {
        ApplyMaterials(*Component);
    }
}

void AStreetRailJunction::PostLoadGame_Implementation(int32 SaveVersion, int32 GameVersion)
{
    Super::PostLoadGame_Implementation(SaveVersion, GameVersion);
    RebuildVisuals();
}

void AStreetRailJunction::PostSerializedFromBlueprint(bool isBlueprintWorld)
{
    Super::PostSerializedFromBlueprint(isBlueprintWorld);
    if (HasAuthority() && !isBlueprintWorld)
    {
        FTimerHandle Handle;
        GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this]() { RemeasureGround(); }),
            JunctionRemeasureDelay, false);
    }
}

void AStreetRailJunction::RemeasureGround()
{
    const TArray<float> Previous = PierGround;
    const float PreviousClearance = GroundClearance;
    MeasureGround(*this, PierGround, GroundClearance);
    if (PierGround != Previous || !FMath::IsNearlyEqual(PreviousClearance, GroundClearance, 1.0f))
    {
        RebuildVisuals();
        FlushNetDormancy();
        ForceNetUpdate();
    }
}

void AStreetRailJunction::RebuildVisuals()
{
    SanitizeJunctionGround(PierGround);
    GroundClearance = SanitizeClearance(GroundClearance);
    UpdateVisuals(*this, PierGround, ShowsBox(GroundClearance), false, Geometry);
    for (UPointLightComponent* Light : Geometry.Lights)
    {
        Light->SetVisibility(bLightsOn);
    }
}

void AStreetRailJunction::ApplyMaterials(UMeshComponent& Component) const
{
    const UStaticMeshComponent* Static = Cast<UStaticMeshComponent>(&Component);
    if (LampMesh && Static && Static->GetStaticMesh() == LampMesh)
    {
        StreetRail::ApplyLampLook(Component, *this, bLightsOn);
        return;
    }
    StreetRail::ApplyMaterials(Component, StructureMaterial, TrimMaterial, bLightsOn ? LedOnMaterial : LedOffMaterial);
}

void AStreetRailJunction::UpdateVisuals(AActor& TargetActor, const TArray<float>& Ground, bool bShowBox, bool bPreview,
    FStreetRailGeometry& Parts) const
{
    int32 MeshIndex = 0;
    int32 LightIndex = 0;
    if (DeckMesh)
    {
        AddMesh(TargetActor, Parts, MeshIndex, DeckMesh, bPreview, FTransform::Identity);
    }
    // Cassone alto 2 m sotto la soletta: sparisce se fondazioni o terreno stanno più in alto del suo fondo.
    if (BoxMesh && bShowBox)
    {
        AddMesh(TargetActor, Parts, MeshIndex, BoxMesh, bPreview, FTransform::Identity);
    }
    const double Top = (bShowBox ? -JunctionBoxDepth : -SlabDepth) + PierIntoDeck;
    for (int32 Index = 0; Index < PierPoints.Num() && PierTrunkMesh; ++Index)
    {
        if (!Ground.IsValidIndex(Index) || Ground[Index] <= NoGround * 0.5f)
        {
            continue;
        }
        const double Height = Top - Ground[Index];
        if (Height < PierMinimumColumn || Height > JunctionMaximumDrop + 1000.0)
        {
            continue;
        }
        const double Base = Ground[Index] - PierFootSink;
        const double Half = JunctionPierHalf + Height / 100.0 / 90.0 * 100.0;
        const FRotator Rotation(0.0, PierPoints[Index].Z, 0.0);
        AddMesh(TargetActor, Parts, MeshIndex, PierTrunkMesh, bPreview,
            FTransform(Rotation, FVector(PierPoints[Index].X, PierPoints[Index].Y, Base),
                FVector(Half / 100.0, Half / 100.0, (Top - Base) / 100.0)));
        if (PierFootMesh)
        {
            AddMesh(TargetActor, Parts, MeshIndex, PierFootMesh, bPreview,
                FTransform(Rotation, FVector(PierPoints[Index].X, PierPoints[Index].Y, Ground[Index] + 30.0),
                    FVector(Half * 1.35 / 100.0, Half * 1.35 / 100.0, 1.3)));
        }
    }
    for (const FTransform& Lamp : LampPoints)
    {
        if (!LampMesh)
        {
            break;
        }
        FVector LightAt;
        AddMesh(TargetActor, Parts, MeshIndex, LampMesh, bPreview, PlaceLamp(LampMesh, Lamp, LightAt));
        if (!bPreview)
        {
            AddLampLight(TargetActor, Parts, LightIndex, LightAt);
        }
    }
    TrimMeshes(Parts, MeshIndex, LightIndex);
    if (!bPreview)
    {
        for (UStaticMeshComponent* Component : Parts.Meshes)
        {
            ApplyMaterials(*Component);
        }
    }
}

void AStreetRailJunction::MeasureGround(const AActor& Origin, TArray<float>& OutPierGround, float& OutClearance) const
{
    OutPierGround.Reset();
    OutClearance = 1.0e7f;
    const UWorld* World = Origin.GetWorld();
    if (!World)
    {
        return;
    }
    const FTransform& Transform = Origin.GetActorTransform();
    for (const FVector& Point : PierPoints)
    {
        const FVector Start = Transform.TransformPosition(FVector(Point.X, Point.Y, JunctionTraceLift));
        const FVector Finish = Transform.TransformPosition(FVector(Point.X, Point.Y, -JunctionMaximumDrop));
        FHitResult Hit;
        OutPierGround.Add(FirstSolid(World, Start, Finish, &Origin, Hit)
            ? float(Transform.InverseTransformPosition(Hit.ImpactPoint).Z) : NoGround);
    }
    for (const FVector& Point : GroundSamples)
    {
        const FVector Start = Transform.TransformPosition(FVector(Point.X, Point.Y, 50.0));
        const FVector Finish = Transform.TransformPosition(FVector(Point.X, Point.Y, -JunctionBoxDepth - 100.0));
        FHitResult Hit;
        if (FirstSolid(World, Start, Finish, &Origin, Hit))
        {
            const double Depth = -Transform.InverseTransformPosition(Hit.ImpactPoint).Z;
            OutClearance = FMath::Min(OutClearance, float(FMath::Max(0.0, Depth)));
        }
    }
    SanitizeJunctionGround(OutPierGround);
}

FVector AStreetRailJunction::GetPlanCenter() const
{
    FBox Bounds(ForceInit);
    for (const FStreetRailBox& Box : ClearanceBoxes)
    {
        const FQuat Rotation(FRotator(0.0, Box.Yaw, 0.0));
        for (const double X : {-1.0, 1.0})
        {
            for (const double Y : {-1.0, 1.0})
            {
                Bounds += Box.Center + Rotation.RotateVector(FVector(X * Box.Extent.X, Y * Box.Extent.Y, 0.0));
            }
        }
    }
    for (const FTransform& Port : Ports)
    {
        Bounds += Port.GetLocation();
    }
    return Bounds.IsValid ? FVector(Bounds.GetCenter().X, Bounds.GetCenter().Y, 0.0) : FVector::ZeroVector;
}

void AStreetRailJunction::MakeClearance(TArray<FFGClearanceData>& Data) const
{
    for (const FStreetRailBox& Box : ClearanceBoxes)
    {
        FFGClearanceData& Clearance = Data.AddDefaulted_GetRef();
        Clearance.ClearanceBox = FBox(-Box.Extent, Box.Extent);
        Clearance.RelativeTransform = FTransform(FRotator(0.0, Box.Yaw, 0.0), Box.Center);
    }
}

void AStreetRailJunction::GetClearanceData_Implementation(TArray<FFGClearanceData>& Data) const
{
    Super::GetClearanceData_Implementation(Data);
    MakeClearance(Data);
}

void AStreetRailJunction::GetChildDismantleActors_Implementation(TArray<AActor*>& Out) const
{
    Super::GetChildDismantleActors_Implementation(Out);
    // Prima segnali e leve, poi i binari su cui stanno.
    for (int32 Pass = 0; Pass < 2; ++Pass)
    {
        for (AFGBuildable* Fixture : Fixtures)
        {
            if (::IsValid(Fixture) && (Pass == 1) == Fixture->IsA<AFGBuildableRailroadTrack>())
            {
                Out.AddUnique(Fixture);
            }
        }
    }
}

void AStreetRailJunction::SpawnFixtures()
{
    UWorld* World = GetWorld();
    if (!World || !TrackClass || !Fixtures.IsEmpty() || TrackPaths.IsEmpty())
    {
        return;
    }
    const FTransform& Transform = GetActorTransform();

    // Estremità di ogni binario e quali coincidono con un altro binario dell'incrocio (scambi, giunti dei segnali):
    // le altre stanno alle porte e si collegano ai viadotti già costruiti.
    TArray<FPathEnd> Ends;
    for (const FStreetRailTrackPath& Path : TrackPaths)
    {
        for (int32 End = 0; End < 2; ++End)
        {
            Ends.Add(PathIsUsable(Path) ? PathEnd(Path, End, Transform) : FPathEnd{FVector(1.0e12), FVector::UpVector});
        }
    }
    const auto Facing = [&](int32 A, int32 B)
    {
        return FVector::Dist(Ends[A].Location, Ends[B].Location) < JointTolerance &&
            FVector::DotProduct(Ends[A].Normal, Ends[B].Normal) < -0.95;
    };

    TArray<AFGBuildableRailroadTrack*> Spawned;
    for (int32 PathIndex = 0; PathIndex < TrackPaths.Num(); ++PathIndex)
    {
        const FStreetRailTrackPath& Path = TrackPaths[PathIndex];
        if (!PathIsUsable(Path))
        {
            Spawned.Add(nullptr);
            continue;
        }
        // Binario non ruotato, punti nel mondo relativi al primo (come i viadotti e RoadMaker).
        const FVector Origin = Transform.TransformPosition(Path.Points[0]);
        const FTransform TrackTransform(FQuat::Identity, Origin);
        AFGBuildableRailroadTrack* Track = World->SpawnActorDeferred<AFGBuildableRailroadTrack>(TrackClass,
            TrackTransform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
        if (!Track)
        {
            UE_LOG(LogStreetRail, Warning, TEXT("Street Rail: binario %d dell'incrocio non creato."), PathIndex);
            Spawned.Add(nullptr);
            continue;
        }
        if (TrackRecipe)
        {
            Track->SetBuiltWithRecipe(TrackRecipe);
        }
        if (TArray<FSplinePointData>* Data = Track->GetMutableSplinePointData())
        {
            Data->Reset();
            for (int32 Point = 0; Point < Path.Points.Num(); ++Point)
            {
                Data->Emplace(Transform.TransformPosition(Path.Points[Point]) - Origin,
                    Transform.TransformVector(Path.Tangents[Point]));
            }
        }
        for (int32 End = 0; End < 2; ++End)
        {
            const int32 Self = PathIndex * 2 + End;
            bool bInternal = false;
            for (int32 Other = 0; Other < Ends.Num(); ++Other)
            {
                if (Other / 2 == PathIndex || !Facing(Self, Other))
                {
                    continue;
                }
                bInternal = true;
                // Collega solo i binari già creati: quelli dopo si collegano a questo quando nascono.
                if (Other / 2 < PathIndex && Spawned[Other / 2])
                {
                    Track->GetConnection(End)->AddConnection(Spawned[Other / 2]->GetConnection(Other % 2));
                }
            }
            if (!bInternal)
            {
                if (UFGRailroadTrackConnectionComponent* Match = FindFreeTrackEnd(World, Ends[Self].Location,
                        Ends[Self].Normal, Spawned))
                {
                    Track->GetConnection(End)->AddConnection(Match);
                }
            }
        }
        Track->FinishSpawning(TrackTransform);
        Spawned.Add(Track);
        Fixtures.Add(Track);
    }

    TArray<AFGBuildableRailroadTrack*> Valid;
    for (AFGBuildableRailroadTrack* Track : Spawned)
    {
        if (Track)
        {
            Valid.Add(Track);
        }
    }
    SpawnSwitchControls(World, SwitchControlClass, SwitchControlRecipe, Valid, Fixtures);

    TArray<AFGBuildableRailroadSignal*> SpawnedSignals;
    for (const FStreetRailSignalSpec& Spec : Signals)
    {
        if (!Spawned.IsValidIndex(Spec.GuardedPath) || !Spawned.IsValidIndex(Spec.ObservedPath) ||
            !Spawned[Spec.GuardedPath] || !Spawned[Spec.ObservedPath])
        {
            continue;
        }
        AFGBuildableRailroadSignal* Signal = SpawnSignal(World, Spec.bPathSignal ? PathSignalClass : BlockSignalClass,
            Spec.bPathSignal ? PathSignalRecipe : BlockSignalRecipe,
            Spawned[Spec.GuardedPath]->GetConnection(Spec.GuardedEnd ? 1 : 0),
            Spawned[Spec.ObservedPath]->GetConnection(Spec.ObservedEnd ? 1 : 0));
        if (Signal)
        {
            Fixtures.Add(Signal);
            SpawnedSignals.Add(Signal);
        }
    }
    UE_LOG(LogStreetRail, Log, TEXT("Street Rail: %s con %d binari, %d leve degli scambi, %d segnali."), *GetName(),
        Valid.Num(), Fixtures.Num() - Valid.Num() - SpawnedSignals.Num(), SpawnedSignals.Num());
    LogSignalsLater(*this, SpawnedSignals);
    FlushNetDormancy();
    ForceNetUpdate();
}

// --------------------------------------------------------------------------------------------- ologramma

AStreetRailJunctionHologram::AStreetRailJunctionHologram()
{
    if (!GetRootComponent())
    {
        SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("JunctionHologramRoot")));
    }
    mSuppressBuildEffect = true;
}

const AStreetRailJunction* AStreetRailJunctionHologram::GetJunctionDefaults() const
{
    const TSubclassOf<AActor> BuildClass = GetBuildClass();
    return BuildClass ? Cast<AStreetRailJunction>(BuildClass->GetDefaultObject()) : nullptr;
}

void AStreetRailJunctionHologram::BeginPlay()
{
    Super::BeginPlay();
    UpdatePreview(true);
}

bool AStreetRailJunctionHologram::IsValidHitResult(const FHitResult& Hit) const
{
    // Ovunque: terreno, rocce, fondazioni, estremità di viadotti e incroci (anche mirando al vuoto oltre di esse).
    if (Hit.bBlockingHit || Super::IsValidHitResult(Hit))
    {
        return true;
    }
    const AStreetRailJunction* Defaults = GetJunctionDefaults();
    FPortMatch Match;
    return Defaults && !Defaults->GetPorts().IsEmpty() &&
        FindPort(*this, Hit, Defaults->GetDeckWidth(), Match) == EPortSearch::Found;
}

bool AStreetRailJunctionHologram::TrySnapToActor(const FHitResult& Hit)
{
    const AStreetRailJunction* Defaults = GetJunctionDefaults();
    FPortMatch Match;
    if (!Defaults || Defaults->GetPorts().IsEmpty() || FindPort(*this, Hit, Defaults->GetDeckWidth(), Match) != EPortSearch::Found)
    {
        mSnappedBuilding = nullptr;
        return false;
    }
    // La porta scelta con la rotella combacia con l'estremità colpita, rivolta al contrario.
    const TArray<FTransform>& Ports = Defaults->GetPorts();
    PortIndex = ((PortIndex % Ports.Num()) + Ports.Num()) % Ports.Num();
    const FTransform Target(FRotator(0.0, Match.Port.Rotator().Yaw + 180.0, 0.0), Match.Port.GetLocation());
    const FTransform Placement = Ports[PortIndex].Inverse() * Target;
    SetActorLocationAndRotation(Placement.GetLocation(), FRotator(0.0, Placement.Rotator().Yaw, 0.0));
    mSnappedBuilding = Cast<AFGBuildable>(Match.Owner);
    bValidPlacement = true;
    UpdatePreview();
    return true;
}

void AStreetRailJunctionHologram::SetHologramLocationAndRotation(const FHitResult& Hit)
{
    const AStreetRailJunction* Defaults = GetJunctionDefaults();
    FPortMatch Port;
    const bool bWrongWidth = Defaults && FindPort(*this, Hit, Defaults->GetDeckWidth(), Port) == EPortSearch::WrongWidth;
    bValidPlacement = Defaults && Hit.bBlockingHit && !bWrongWidth;
    const FVector Aim = Hit.TraceEnd - Hit.TraceStart;
    // Sulle fondazioni prende il loro verso e la loro griglia da 1 m (0.2.3: prima restava un po' storto).
    const AFGBuildableFoundation* Foundation = GetHitFoundation(Hit);
    const double BaseYaw = Foundation ? Foundation->GetActorRotation().Yaw : FMath::GridSnap(Aim.Rotation().Yaw, 15.0);
    const double Yaw = FMath::UnwindDegrees(BaseYaw + FreeYaw);
    // Libero: il centro dell'incrocio sta sul punto mirato (non l'estremità d'ingresso), così si vede e si sposta meglio.
    const FRotator Rotation(0.0, Yaw, 0.0);
    const FVector Center = Defaults ? Rotation.RotateVector(Defaults->GetPlanCenter()) : FVector::ZeroVector;
    const FVector Point = Foundation ? SnapToFoundationGrid(*Foundation, Hit.ImpactPoint, FoundationGrid) : FVector(Hit.ImpactPoint);
    SetActorLocationAndRotation(Point + FVector(0, 0, 2) - Center, Rotation);
    UpdatePreview();
}

void AStreetRailJunctionHologram::ScrollRotate(int32 Delta, int32 Step)
{
    // Agganciato: la rotella sceglie quale estremità dell'incrocio va sul viadotto. Libero: lo ruota di 15°.
    if (mSnappedBuilding)
    {
        PortIndex += Delta > 0 ? 1 : -1;
    }
    else
    {
        FreeYaw = FMath::UnwindDegrees(FreeYaw + Delta * 15.0);
    }
}

void AStreetRailJunctionHologram::UpdatePreview(bool bForce)
{
    const FTransform& Current = GetActorTransform();
    if (!bForce && Current.GetLocation().Equals(LastPreviewTransform.GetLocation(), 1.0) &&
        FMath::IsNearlyZero(FRotator::NormalizeAxis(Current.Rotator().Yaw - LastPreviewTransform.Rotator().Yaw), 0.1))
    {
        return;
    }
    LastPreviewTransform = Current;
    if (const AStreetRailJunction* Defaults = GetJunctionDefaults())
    {
        if (IsLocalHologram())
        {
            Defaults->MeasureGround(*this, PierGround, GroundClearance);
        }
        Defaults->UpdateVisuals(*this, PierGround, AStreetRailJunction::ShowsBox(GroundClearance), true, Geometry);
        Clearance.Reset();
        Defaults->MakeClearance(Clearance);
    }
    SetMaterialState(GetHologramMaterialState());
}

void AStreetRailJunctionHologram::SetupPendingConstructionHologram(AFGHologram* FromHologram)
{
    Super::SetupPendingConstructionHologram(FromHologram);
    if (const AStreetRailJunctionHologram* Source = Cast<AStreetRailJunctionHologram>(FromHologram))
    {
        PierGround = Source->PierGround;
        GroundClearance = Source->GroundClearance;
    }
    if (const AStreetRailJunction* Defaults = GetJunctionDefaults())
    {
        Defaults->UpdateVisuals(*this, PierGround, AStreetRailJunction::ShowsBox(GroundClearance), true, Geometry);
        Clearance.Reset();
        Defaults->MakeClearance(Clearance);
    }
    SetMaterialState(GetHologramMaterialState());
}

void AStreetRailJunctionHologram::SerializeConstructMessage(FArchive& Archive, FNetConstructionID Id)
{
    Super::SerializeConstructMessage(Archive, Id);
    // Le quote misurate dal client viaggiano con la posa: il server non rifà la misura.
    Archive << PierGround << GroundClearance;
    SanitizeJunctionGround(PierGround);
    GroundClearance = SanitizeClearance(GroundClearance);
    if (Archive.IsLoading())
    {
        bValidPlacement = true;
        Clearance.Reset();
        if (const AStreetRailJunction* Defaults = GetJunctionDefaults())
        {
            Defaults->MakeClearance(Clearance);
        }
    }
}

TArray<FItemAmount> AStreetRailJunctionHologram::GetCost(bool bIncludeChildren) const
{
    // Impalcato e binari dalla ricetta dell'incrocio; i segnali preinstallati costano come quelli vanilla.
    TArray<FItemAmount> Cost = Super::GetCost(bIncludeChildren);
    if (const AStreetRailJunction* Defaults = GetJunctionDefaults())
    {
        const int32 PathSignals = Defaults->GetPathSignalCount();
        AddRecipeCost(this, Defaults->GetPathSignalRecipe(), PathSignals, Cost);
        AddRecipeCost(this, Defaults->GetBlockSignalRecipe(), Defaults->GetSignalCount() - PathSignals, Cost);
    }
    return Cost;
}

void AStreetRailJunctionHologram::GetIgnoredClearanceActors(TSet<AActor*>& IgnoredActors) const
{
    Super::GetIgnoredClearanceActors(IgnoredActors);
    CollectRailActors(mSnappedBuilding, IgnoredActors);
}

void AStreetRailJunctionHologram::CheckValidFloor()
{
    if (!bValidPlacement)
    {
        AddConstructDisqualifier(UFGCDInvalidPlacement::StaticClass());
    }
}

void AStreetRailJunctionHologram::ConfigureActor(AFGBuildable* Building) const
{
    Super::ConfigureActor(Building);
    if (AStreetRailJunction* Junction = Cast<AStreetRailJunction>(Building))
    {
        Junction->PierGround = PierGround;
        Junction->GroundClearance = GroundClearance;
        Junction->bSpawnFixturesOnBeginPlay = true;
    }
}

void AStreetRailJunctionHologram::GetClearanceData(TArray<const FFGClearanceData*>& Data) const
{
    for (const FFGClearanceData& Box : Clearance)
    {
        Data.Add(&Box);
    }
}

void AStreetRailJunctionHologram::SetMaterialState(EHologramMaterialState State)
{
    Super::SetMaterialState(State);
    const int32 Stencil = GetStencilForHologramMaterialState(State);
    for (UStaticMeshComponent* Component : Geometry.Meshes)
    {
        Component->SetCustomDepthStencilValue(Stencil);
    }
}
