#include "StreetRailViaduct.h"

#include "StreetRailJunction.h"
#include "StreetRailShared.h"

#include "Buildables/FGBuildableFoundation.h"
#include "Buildables/FGBuildableRailroadSignal.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "Components/PointLightComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FGConstructDisqualifier.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FGTimeSubsystem.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Volume.h"
#include "Net/UnrealNetwork.h"
#include "TimerManager.h"

using namespace StreetRail;

namespace
{
    constexpr double SectionLength = 1600.0;        // pezzo di soletta (mesh da 16 m)
    constexpr double MinimumLength = 1600.0;        // un binario vanilla è lungo almeno 12 m
    constexpr double MaximumLength = 100000.0;      // 1 km tra le estremità
    constexpr double MaximumGrade = 0.28;           // circa 15,6° nel punto più ripido: i treni la salgono
    constexpr double MaximumRaise = 30000.0;        // partenza e arrivo sollevabili fino a 300 m
    constexpr double RaiseStep = 100.0;
    constexpr double MinimumRadius = 2400.0;        // raggio dell'asse: il binario interno del doppio resta sopra 15 m
                                                    // (il raggio minimo dei binari vanilla)

    // Binari vanilla: tratti di al massimo 96 m (oltre i 100 m i treni deragliano ai giunti), un punto ogni 12 m.
    constexpr double TrackPieceLength = 9600.0;
    constexpr double TrackPointSpacing = 1200.0;

    // Impalcato del moderno: soletta e sbalzi nella mesh fino a 62 cm, sotto il cassone alto 2 m, piatto su tutta
    // la lunghezza (0.2.3, richiesta dell'utente: niente parte più alta sopra i piloni). DepthAtPier resta solo come
    // profondità delle misure del terreno sotto l'impalcato.
    constexpr double DepthMidSpan = 200.0;
    constexpr double DepthAtPier = 440.0;
    constexpr double BoxPieceLength = 800.0;

    constexpr double PierSpacing = 4000.0;
    constexpr double PierYHeight = 1600.0;          // sopra i 16 m il pilone si apre a Y
    constexpr double PierArmReach = 650.0;          // i bracci reggono il cassone a 6,5 m dal pilone
    constexpr double PierTraceLift = 100.0;
    constexpr double PierMaximumDrop = 60000.0;     // piloni fino a 600 m
    constexpr float PierNoGround = StreetRail::NoGround;
    constexpr int32 PierMaximumValues = 32;          // 1 km / 40 m = 25 piloni
    constexpr double PierBuriedCheck = 5000.0;
    constexpr double PierPlinthHalfWidth = 150.0;
    constexpr double PierPlinthMaximumStep = 300.0;

    constexpr double LampSpacing = 5000.0;          // un lampione ogni 50 m, alternati sui due lati (0.2.2)
    constexpr double LampInset = 15.0;              // palo sul bordo, 15 cm dentro

    // Franco sotto l'impalcato misurato ogni 2,5 m: il cassone non scende sotto le fondazioni o il terreno.
    constexpr double DeckGroundSpacing = 250.0;
    constexpr int32 DeckGroundMaximumValues = 402;  // 1 km / 2,5 m + 1
    constexpr double DeckGroundLift = 50.0;         // la misura parte 50 cm sopra l'impalcato
    constexpr double DeckGroundReach = 250.0;       // e guarda i punti vicini: un pezzo di cassone è lungo 8 m
    constexpr double BoxMinimumDepth = 15.0;        // sotto i 15 cm il pezzo di cassone non si mette
    constexpr double LegacyRemeasureDelay = 6.0;    // viadotti della 0.1.0: misura dopo il caricamento delle fondazioni

    FVector ExitDirection(const FStreetRailRoute& Route)
    {
        return FRotator(0.0, Route.EndYaw, 0.0).Vector();
    }

    // Lunghezza lungo il tracciato e passaggio da distanza a parametro della curva.
    struct FRouteSampler
    {
        static constexpr int32 Samples = 512;
        const FStreetRailRoute& Route;
        double Distances[Samples + 1] = {};
        double Length = 0.0;

        explicit FRouteSampler(const FStreetRailRoute& InRoute) : Route(InRoute)
        {
            FVector Previous = Route.Position(0.0);
            for (int32 Index = 1; Index <= Samples; ++Index)
            {
                const FVector Point = Route.Position(double(Index) / Samples);
                Distances[Index] = Distances[Index - 1] + FVector::Distance(Point, Previous);
                Previous = Point;
            }
            Length = Distances[Samples];
        }

        double AlphaAt(double Distance) const
        {
            Distance = FMath::Clamp(Distance, 0.0, Length);
            int32 Low = 0;
            int32 High = Samples;
            while (High - Low > 1)
            {
                const int32 Middle = (Low + High) / 2;
                (Distances[Middle] < Distance ? Low : High) = Middle;
            }
            const double Span = Distances[High] - Distances[Low];
            const double Fraction = Span > UE_KINDA_SMALL_NUMBER ? (Distance - Distances[Low]) / Span : 0.0;
            return (Low + Fraction) / Samples;
        }

        FVector Point(double Distance) const { return Route.Position(AlphaAt(Distance)); }

        FVector Right(double Distance) const
        {
            const FVector Direction = Route.Tangent(AlphaAt(Distance));
            return FVector(-Direction.Y, Direction.X, 0.0).GetSafeNormal();
        }

        // Punto su una linea parallela all'asse (binario a Offset cm dal centro, positivo a destra).
        FVector OffsetPoint(double Distance, double Offset) const
        {
            return Point(Distance) + Right(Distance) * Offset;
        }

        // Derivata rispetto alla distanza lungo l'asse della linea parallela.
        FVector OffsetDerivative(double Distance, double Offset) const
        {
            constexpr double Step = 50.0;
            const double From = FMath::Max(0.0, Distance - Step);
            const double To = FMath::Min(Length, Distance + Step);
            return (OffsetPoint(To, Offset) - OffsetPoint(From, Offset)) / FMath::Max(To - From, 1.0);
        }
    };

    struct FPierFrame
    {
        double Distance = 0.0;
        FVector Center;
        FRotator Rotation;
        FVector Forward;
        FVector Right;
    };

    int32 PierCount(double Length)
    {
        return FMath::Max(1, FMath::CeilToInt(Length / PierSpacing));
    }

    // Piloni equidistanti, a metà dei tratti: le estremità del viadotto cadono sempre a metà campata.
    TArray<FPierFrame> PierFrames(const FRouteSampler& Sampler, double Spacing)
    {
        TArray<FPierFrame> Frames;
        const int32 Count = FMath::Max(1, FMath::CeilToInt(Sampler.Length / Spacing));
        for (int32 Index = 0; Index < Count; ++Index)
        {
            FPierFrame& Frame = Frames.AddDefaulted_GetRef();
            Frame.Distance = Sampler.Length * (Index + 0.5) / Count;
            const double Alpha = Sampler.AlphaAt(Frame.Distance);
            Frame.Center = Sampler.Route.Position(Alpha);
            Frame.Rotation = FRotator(0.0, Sampler.Route.Tangent(Alpha).Rotation().Yaw, 0.0);
            Frame.Forward = Frame.Rotation.Vector();
            Frame.Right = Frame.Rotation.RotateVector(FVector::RightVector);
        }
        return Frames;
    }

    // Altezza del cassone: uguale ovunque (piatto), così anche due viadotti agganciati hanno la stessa sezione.
    double DeckDepthAt(double /*Distance*/, double /*Length*/)
    {
        return DepthMidSpan; // cassone piatto
    }

    void SanitizeGround(TArray<float>& Values, int32 Maximum)
    {
        if (Values.Num() > Maximum)
        {
            Values.SetNum(Maximum);
        }
        for (float& Value : Values)
        {
            Value = FMath::IsFinite(Value) ? FMath::Clamp(Value, PierNoGround, 100000.0f) : PierNoGround;
        }
    }

    void SanitizeRoute(FStreetRailRoute& Route)
    {
        SanitizeGround(Route.PierGround, PierMaximumValues);
        SanitizeGround(Route.DeckGround, DeckGroundMaximumValues);
    }

    int32 DeckGroundCount(double Length)
    {
        return FMath::Min(DeckGroundMaximumValues, FMath::CeilToInt(Length / DeckGroundSpacing) + 1);
    }

    // Altezza disponibile per l'impalcato in Distance (dall'estradosso a ciò che c'è sotto), la più piccola tra i punti
    // misurati vicini; senza misure (viadotti della 0.1.0 non ancora rimisurati) nessun limite.
    double DeckClearanceAt(const FStreetRailRoute& Route, double Distance, double Length, double DeckZ)
    {
        const int32 Count = Route.DeckGround.Num();
        if (Count < 2 || Count != DeckGroundCount(Length))
        {
            return TNumericLimits<double>::Max();
        }
        const double Step = Length / (Count - 1);
        const int32 First = FMath::Clamp(FMath::FloorToInt((Distance - DeckGroundReach) / Step), 0, Count - 1);
        const int32 Last = FMath::Clamp(FMath::CeilToInt((Distance + DeckGroundReach) / Step), 0, Count - 1);
        double Lowest = TNumericLimits<double>::Max();
        for (int32 Index = First; Index <= Last; ++Index)
        {
            if (Route.DeckGround[Index] > PierNoGround * 0.5f)
            {
                Lowest = FMath::Min(Lowest, DeckZ - Route.DeckGround[Index]);
            }
        }
        return Lowest;
    }

    // Segnali di blocco ai giunti interni: solo sul doppio binario, uno per binario a ogni giunto tra i tratti.
    int32 TrackPieceCount(double Length)
    {
        return FMath::Max(1, FMath::CeilToInt(Length / TrackPieceLength));
    }

    USplineMeshComponent* SplinePiece(AActor& Owner, TArray<TObjectPtr<USplineMeshComponent>>& Pieces, int32 Index,
        UStaticMesh* Mesh, bool bPreview, bool bCollision, const TCHAR* Prefix)
    {
        if (Index == Pieces.Num())
        {
            USplineMeshComponent* Piece = NewObject<USplineMeshComponent>(&Owner, BuiltComponentName(bPreview, Prefix, Index));
            if (!bPreview)
            {
                Piece->SetNetAddressable();
            }
            Owner.AddInstanceComponent(Piece);
            Piece->SetupAttachment(Owner.GetRootComponent());
            Piece->SetMobility(EComponentMobility::Movable);
            Piece->SetForwardAxis(ESplineMeshAxis::X, false);
            Piece->SetGenerateOverlapEvents(false);
            Piece->SetCollisionProfileName(bPreview || !bCollision ? TEXT("NoCollision") : TEXT("BlockAll"));
            Piece->SetCastShadow(!bPreview);
            Piece->SetRenderCustomDepth(bPreview);
            Pieces.Add(Piece);
        }
        USplineMeshComponent* Piece = Pieces[Index];
        if (Piece->GetStaticMesh() != Mesh)
        {
            Piece->SetStaticMesh(Mesh);
        }
        return Piece;
    }

    void FinishPiece(USplineMeshComponent* Piece)
    {
        if (Piece->IsRegistered())
        {
            Piece->UpdateMesh();
        }
        else
        {
            Piece->RegisterComponent();
        }
    }

    void TrimPieces(TArray<TObjectPtr<USplineMeshComponent>>& Pieces, int32 Count)
    {
        while (Pieces.Num() > Count)
        {
            DestroyNamedComponent(Pieces.Pop());
        }
    }

}

// --------------------------------------------------------------------------------------------- tracciato

FVector FStreetRailRoute::Position(double Alpha) const
{
    const double Length = End.Size2D();
    return FMath::CubicInterp(FVector::ZeroVector, FVector(Length, 0.0, 0.0), End, ExitDirection(*this) * Length, Alpha);
}

FVector FStreetRailRoute::Tangent(double Alpha) const
{
    const double Length = End.Size2D();
    return FMath::CubicInterpDerivative(FVector::ZeroVector, FVector(Length, 0.0, 0.0),
        End, ExitDirection(*this) * Length, Alpha);
}

bool FStreetRailRoute::IsValid() const
{
    const double Length = End.Size2D();
    if (End.ContainsNaN() || !FMath::IsFinite(EndYaw) ||
        Length < MinimumLength || End.Size() > MaximumLength || End.X <= 0.0 || FMath::Abs(EndYaw) > 120.0)
    {
        return false;
    }
    const FVector StartDerivative(Length, 0.0, 0.0);
    const FVector EndDerivative = ExitDirection(*this) * Length;
    const FVector FirstAcceleration = 6.0 * End - 4.0 * StartDerivative - 2.0 * EndDerivative;
    const FVector LastAcceleration = -6.0 * End + 2.0 * StartDerivative + 4.0 * EndDerivative;
    for (int32 Sample = 0; Sample <= 24; ++Sample)
    {
        const double Alpha = Sample / 24.0;
        const FVector Velocity = Tangent(Alpha);
        const FVector Acceleration = FMath::Lerp(FirstAcceleration, LastAcceleration, Alpha);
        const double Speed = Velocity.Size2D();
        const double Cross = FMath::Abs(Velocity.X * Acceleration.Y - Velocity.Y * Acceleration.X);
        if (Speed < Length * 0.25 || FMath::Abs(Velocity.Z) > MaximumGrade * Speed ||
            Cross * MinimumRadius > Speed * Speed * Speed)
        {
            return false;
        }
    }
    return true;
}

void FStreetRailRoute::MakeClearance(TArray<FFGClearanceData>& Data, double Width) const
{
    // Box sopra il piano dell'impalcato, ogni 4 m circa; il primo e l'ultimo arretrano verso il giunto (Street 32).
    const FRouteSampler Sampler(*this);
    const int32 Count = FMath::Max(2, FMath::CeilToInt(Sampler.Length / 400.0));
    for (int32 Index = 0; Index < Count; ++Index)
    {
        const FVector Start = Position(double(Index) / Count);
        const FVector Finish = Position(double(Index + 1) / Count);
        const FVector Delta = Finish - Start;
        const double HalfWidth = Width * 0.5 - 15.0;
        FVector Center = (Start + Finish) * 0.5;
        double Pull = 0.0;
        if (Index == 0 || Index == Count - 1)
        {
            const FVector Port = Tangent(Index == 0 ? 0.0 : 1.0).GetSafeNormal2D();
            Pull = HalfWidth * FMath::Abs(FVector::CrossProduct(Delta.GetSafeNormal2D(), Port).Z);
            Center += Delta.GetSafeNormal() * (Index == 0 ? Pull * 0.5 : -Pull * 0.5);
        }
        const FVector Extent(FMath::Max(5.0, Delta.Size() * 0.5 - 12.0 - Pull * 0.5), HalfWidth, 15.0);
        FFGClearanceData& Box = Data.AddDefaulted_GetRef();
        Box.ClearanceBox = FBox(-Extent, Extent);
        Box.RelativeTransform = FTransform(Delta.Rotation(), Center + FVector(0, 0, 18));
    }
}

// --------------------------------------------------------------------------------------------- viadotto

AStreetRailViaduct::AStreetRailViaduct()
{
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("ViaductRoot")));
    PrimaryActorTick.bCanEverTick = false;
    mHologramClass = AStreetRailHologram::StaticClass();
    mSkipBuildEffect = true;
    mAllowColoring = false;
    mAllowPatterning = false;
    mShouldApplyCustomizationData = false;
    mIsConsideredForBaseWeightValue = 0.0f;
    bReplicates = true;
    TrackOffsets.Add(0.0f);
}

void AStreetRailViaduct::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(AStreetRailViaduct, Route);
    DOREPLIFETIME(AStreetRailViaduct, Tracks);
    DOREPLIFETIME(AStreetRailViaduct, Signals);
}

void AStreetRailViaduct::BeginPlay()
{
    Super::BeginPlay();
    if (GetNetMode() != NM_DedicatedServer)
    {
        if (AFGTimeOfDaySubsystem* Time = AFGTimeOfDaySubsystem::Get(this))
        {
            bLightsOn = Time->IsNight();
            Time->mOnDayStateDelegate.AddUniqueDynamic(this, &AStreetRailViaduct::OnDayStateChanged);
        }
    }
    RebuildRoute();
    if (bSpawnTracksOnBeginPlay && HasAuthority())
    {
        bSpawnTracksOnBeginPlay = false;
        // Al tick successivo: la costruzione del viadotto (effetti, registrazione) è finita.
        GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this]() { SpawnTracks(); }));
    }
    else if (HasAuthority() && Route.IsValid() && Route.DeckGround.IsEmpty())
    {
        // Viadotto della 0.1.0: misura il franco sotto l'impalcato quando le fondazioni intorno sono caricate.
        FTimerHandle Handle;
        GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this]() { RemeasureGround(); }),
            LegacyRemeasureDelay, false);
    }
}

void AStreetRailViaduct::EndPlay(const EEndPlayReason::Type Reason)
{
    if (GetNetMode() != NM_DedicatedServer)
    {
        if (AFGTimeOfDaySubsystem* Time = AFGTimeOfDaySubsystem::Get(this))
        {
            Time->mOnDayStateDelegate.RemoveDynamic(this, &AStreetRailViaduct::OnDayStateChanged);
        }
    }
    Super::EndPlay(Reason);
}

void AStreetRailViaduct::OnDayStateChanged(bool bIsDay)
{
    // Di notte lampioni e strisce LED accesi (luce e materiale), di giorno spenti.
    bLightsOn = !bIsDay;
    for (UPointLightComponent* Light : Geometry.Lights)
    {
        Light->SetVisibility(bLightsOn);
    }
    for (USplineMeshComponent* Piece : Geometry.DeckPieces)
    {
        ApplyMaterials(*Piece);
    }
    for (UStaticMeshComponent* Component : Geometry.Meshes)
    {
        ApplyMaterials(*Component);
    }
}

void AStreetRailViaduct::PostLoadGame_Implementation(int32 SaveVersion, int32 GameVersion)
{
    Super::PostLoadGame_Implementation(SaveVersion, GameVersion);
    RebuildRoute();
}

void AStreetRailViaduct::PostSerializedFromBlueprint(bool isBlueprintWorld)
{
    Super::PostSerializedFromBlueprint(isBlueprintWorld);
    // Come Street 32: le quote del terreno del progetto si rimisurano dove il progetto viene posato.
    if (HasAuthority() && !isBlueprintWorld)
    {
        GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this]() { RemeasureGround(); }));
    }
}

void AStreetRailViaduct::RemeasureGround()
{
    const TArray<float> PreviousPiers = Route.PierGround;
    const TArray<float> PreviousDeck = Route.DeckGround;
    MeasureGround(*this, Route);
    if (Route.PierGround != PreviousPiers || Route.DeckGround != PreviousDeck)
    {
        RebuildRoute();
        FlushNetDormancy();
        ForceNetUpdate();
    }
}

void AStreetRailViaduct::SetRoute(const FStreetRailRoute& NewRoute)
{
    Route = NewRoute;
    RebuildRoute();
}

void AStreetRailViaduct::RebuildRoute()
{
    SanitizeRoute(Route);
    RoutePorts.Reset();
    if (Route.IsValid())
    {
        RoutePorts.Emplace(FRotator(0, 180, 0), FVector::ZeroVector);
        RoutePorts.Emplace(FRotator(0, Route.EndYaw, 0), Route.End);
    }
    UpdateGeometry(*this, Route, false, Geometry);
    for (UPointLightComponent* Light : Geometry.Lights)
    {
        Light->SetVisibility(bLightsOn);
    }
}

void AStreetRailViaduct::ApplyMaterials(UMeshComponent& Component) const
{
    const UStaticMeshComponent* Static = Cast<UStaticMeshComponent>(&Component);
    if (LampMesh && Static && Static->GetStaticMesh() == LampMesh)
    {
        StreetRail::ApplyLampLook(Component, *this, bLightsOn);
        return;
    }
    StreetRail::ApplyMaterials(Component, StructureMaterial, TrimMaterial, bLightsOn ? LedOnMaterial : LedOffMaterial);
}

int32 AStreetRailViaduct::GetSignalCount(const FStreetRailRoute& CurrentRoute) const
{
    if (!BlockSignalClass || TrackOffsets.Num() < 2 || !CurrentRoute.IsValid())
    {
        return 0;
    }
    const FRouteSampler Sampler(CurrentRoute);
    return (TrackPieceCount(Sampler.Length) - 1) * TrackOffsets.Num();
}

int32 AStreetRailViaduct::GetDismantleRefundReturnsMultiplier() const
{
    // Il costo è per pezzo da 16 m (come l'ologramma): anche il rimborso.
    if (!Route.IsValid())
    {
        return 1;
    }
    const FRouteSampler Sampler(Route);
    return FMath::Max(1, FMath::CeilToInt(Sampler.Length / SectionLength));
}

void AStreetRailViaduct::UpdateGeometry(AActor& TargetActor, const FStreetRailRoute& CurrentRoute, bool bPreview,
    FStreetRailGeometry& Parts) const
{
    const bool bValid = CurrentRoute.IsValid();
    const FRouteSampler Sampler(CurrentRoute);
    const double Length = bValid ? Sampler.Length : 0.0;

    // Soletta: pezzi da 16 m lungo la curva.
    const int32 DeckCount = DeckMesh && bValid ? FMath::Max(1, FMath::CeilToInt(Length / SectionLength)) : 0;
    for (int32 Index = 0; Index < DeckCount; ++Index)
    {
        const double Start = double(Index) / DeckCount;
        const double End = double(Index + 1) / DeckCount;
        USplineMeshComponent* Piece = SplinePiece(TargetActor, Parts.DeckPieces, Index, DeckMesh, bPreview, true, TEXT("StreetRailDeck"));
        if (!bPreview)
        {
            ApplyMaterials(*Piece);
        }
        Piece->SetStartAndEnd(CurrentRoute.Position(Start), CurrentRoute.Tangent(Start) / DeckCount,
            CurrentRoute.Position(End), CurrentRoute.Tangent(End) / DeckCount, false);
        FinishPiece(Piece);
    }
    TrimPieces(Parts.DeckPieces, DeckCount);

    // Cassone: tratti tra estremità e piloni, divisi in pezzi da 8 m al massimo. La mesh è alta 1 m: la scala
    // verticale dà l'altezza del cassone in ogni punto, lo spostamento lo mette sotto la soletta. Sopra fondazioni o
    // terreno vicini il cassone si accorcia fino a ciò che sta sotto, e sparisce dove non c'è posto.
    int32 BoxIndex = 0;
    if (BoxMesh && bValid)
    {
        TArray<double> Marks;
        Marks.Add(0.0);
        const int32 Piers = PierCount(Length);
        for (int32 Pier = 0; Pier < Piers; ++Pier)
        {
            Marks.Add(Length * (Pier + 0.5) / Piers);
        }
        Marks.Add(Length);
        const auto BoxDepth = [&](double Distance)
        {
            const double Clearance = DeckClearanceAt(CurrentRoute, Distance, Length, Sampler.Point(Distance).Z);
            return FMath::Min(DeckDepthAt(Distance, Length), Clearance) - SlabDepth;
        };
        for (int32 Span = 0; Span + 1 < Marks.Num(); ++Span)
        {
            const int32 Count = FMath::Max(1, FMath::CeilToInt((Marks[Span + 1] - Marks[Span]) / BoxPieceLength));
            for (int32 Index = 0; Index < Count; ++Index)
            {
                const double From = FMath::Lerp(Marks[Span], Marks[Span + 1], double(Index) / Count);
                const double To = FMath::Lerp(Marks[Span], Marks[Span + 1], double(Index + 1) / Count);
                const double DepthFrom = BoxDepth(From);
                const double DepthTo = BoxDepth(To);
                if (DepthFrom < BoxMinimumDepth && DepthTo < BoxMinimumDepth)
                {
                    continue;
                }
                const double AlphaFrom = Sampler.AlphaAt(From);
                const double AlphaTo = Sampler.AlphaAt(To);
                USplineMeshComponent* Piece = SplinePiece(TargetActor, Parts.BoxPieces, BoxIndex++, BoxMesh, bPreview, true, TEXT("StreetRailBox"));
                if (!bPreview)
                {
                    ApplyMaterials(*Piece);
                }
                const double Span01 = AlphaTo - AlphaFrom;
                Piece->SetStartAndEnd(CurrentRoute.Position(AlphaFrom), CurrentRoute.Tangent(AlphaFrom) * Span01,
                    CurrentRoute.Position(AlphaTo), CurrentRoute.Tangent(AlphaTo) * Span01, false);
                Piece->SetStartOffset(FVector2D(0.0, -SlabDepth), false);
                Piece->SetEndOffset(FVector2D(0.0, -SlabDepth), false);
                Piece->SetStartScale(FVector2D(1.0, FMath::Max(DepthFrom, 1.0) / 100.0), false);
                Piece->SetEndScale(FVector2D(1.0, FMath::Max(DepthTo, 1.0) / 100.0), false);
                FinishPiece(Piece);
            }
        }
    }
    TrimPieces(Parts.BoxPieces, BoxIndex);

    int32 MeshIndex = 0;
    int32 LightIndex = 0;
    if (bValid)
    {
        // Piloni a Y (o colonne sotto i 16 m) fino al terreno misurato al momento della posa.
        const double BoxHalfBottom = (0.30 * DeckWidth + 40.0) * 0.62;
        const double PierHalfAcross = BoxHalfBottom * 0.85;
        const TArray<FPierFrame> Frames = PierFrames(Sampler, PierSpacing);
        for (int32 Index = 0; Index < Frames.Num() && PierTrunkMesh && PierArmMesh; ++Index)
        {
            const FPierFrame& Frame = Frames[Index];
            if (!CurrentRoute.PierGround.IsValidIndex(Index) || CurrentRoute.PierGround[Index] <= PierNoGround * 0.5f)
            {
                continue; // nessun terreno sotto (o dato mancante): niente pilone
            }
            const double Ground = CurrentRoute.PierGround[Index];
            const double Top = Frame.Center.Z - DepthMidSpan + PierIntoDeck;
            const double Height = Top - Ground;
            if (Height < PierMinimumColumn || Height > PierMaximumDrop + 1000.0)
            {
                continue; // l'impalcato poggia sul terreno (o dati alterati)
            }
            const double Base = Ground - PierFootSink;
            const double Meters = Height / 100.0;
            const FVector Foot(Frame.Center.X, Frame.Center.Y, Base);
            if (Height > PierYHeight)
            {
                // Tronco rastremato fino all'attacco dei bracci, poi due bracci verso il cassone.
                const double Split = Top - FMath::Min(1100.0, 0.36 * Height);
                const double HalfAlong = 190.0 + Meters / 90.0 * 100.0;
                const double HalfAcross = PierHalfAcross + Meters / 80.0 * 100.0;
                AddMesh(TargetActor, Parts, MeshIndex, PierTrunkMesh, bPreview,
                    FTransform(Frame.Rotation, Foot, FVector(HalfAlong / 100.0, HalfAcross / 100.0, (Split - Base) / 100.0)));
                for (const double Side : {-1.0, 1.0})
                {
                    const FVector ArmFoot = FVector(Frame.Center.X, Frame.Center.Y, Split) + Frame.Forward * (Side * 55.0);
                    const double ArmDistance = FMath::Clamp(Frame.Distance + Side * PierArmReach, 0.0, Length);
                    const FVector Deck = Sampler.Point(ArmDistance);
                    const FVector ArmTop(Deck.X, Deck.Y, Deck.Z - DeckDepthAt(ArmDistance, Length) + PierIntoDeck);
                    const FVector Axis = ArmTop - ArmFoot;
                    const FRotator ArmRotation = FRotationMatrix::MakeFromZX(Axis.GetSafeNormal(), Frame.Forward).Rotator();
                    AddMesh(TargetActor, Parts, MeshIndex, PierArmMesh, bPreview,
                        FTransform(ArmRotation, ArmFoot, FVector(0.80, PierHalfAcross / 100.0, Axis.Size() / 100.0)));
                }
                if (PierFootMesh)
                {
                    AddMesh(TargetActor, Parts, MeshIndex, PierFootMesh, bPreview,
                        FTransform(Frame.Rotation, FVector(Frame.Center.X, Frame.Center.Y, Ground + 30.0),
                            FVector(HalfAlong * 1.35 / 100.0, HalfAcross * 1.35 / 100.0, 1.3)));
                }
            }
            else
            {
                AddMesh(TargetActor, Parts, MeshIndex, PierArmMesh, bPreview,
                    FTransform(Frame.Rotation, Foot, FVector(1.5, PierHalfAcross / 100.0, (Top - Base) / 100.0)));
                if (PierFootMesh)
                {
                    AddMesh(TargetActor, Parts, MeshIndex, PierFootMesh, bPreview,
                        FTransform(Frame.Rotation, FVector(Frame.Center.X, Frame.Center.Y, Ground + 30.0),
                            FVector(2.0, PierHalfAcross * 1.35 / 100.0, 1.3)));
                }
            }
        }

        // Lampioni moderni, alternati sui due bordi.
        if (LampMesh)
        {
            const TArray<FPierFrame> Lamps = PierFrames(Sampler, LampSpacing);
            for (int32 Index = 0; Index < Lamps.Num(); ++Index)
            {
                const FPierFrame& Frame = Lamps[Index];
                const double Side = Index % 2 == 0 ? 1.0 : -1.0;
                const FVector Foot = Frame.Center + Frame.Right * (Side * (DeckWidth * 0.5 - LampInset)) + FVector(0, 0, 18.0);
                // Punto sul cordolo con -Y verso l'asse: sul lato destro così, sul sinistro girato.
                const FRotator Rotation(0.0, Frame.Rotation.Yaw + (Side > 0.0 ? 0.0 : 180.0), 0.0);
                FVector LightAt;
                AddMesh(TargetActor, Parts, MeshIndex, LampMesh, bPreview, PlaceLamp(LampMesh, FTransform(Rotation, Foot), LightAt));
                if (!bPreview)
                {
                    AddLampLight(TargetActor, Parts, LightIndex, LightAt);
                }
            }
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

void AStreetRailViaduct::MeasureGround(const AActor& Origin, FStreetRailRoute& CurrentRoute) const
{
    CurrentRoute.PierGround.Reset();
    CurrentRoute.DeckGround.Reset();
    const UWorld* World = Origin.GetWorld();
    if (!World || !CurrentRoute.IsValid())
    {
        return;
    }
    const FTransform& Transform = Origin.GetActorTransform();
    const FRouteSampler Sampler(CurrentRoute);
    for (const FPierFrame& Frame : PierFrames(Sampler, PierSpacing))
    {
        if (!PierTrunkMesh)
        {
            break;
        }
        const double Top = Frame.Center.Z - DepthMidSpan + PierIntoDeck;
        const double Drop = PierTraceLift + (Frame.Center.Z - Top) + PierMaximumDrop;
        const FVector Local = Frame.Center + FVector(0, 0, PierTraceLift);
        const FVector Start = Transform.TransformPosition(Local);
        float Ground = PierNoGround;
        // Pilone sepolto (il viadotto attraversa un pendio): come Street 32, il pilone non si mette.
        bool bBuried = false;
        FHitResult Above;
        const FVector High = Start + FVector(0, 0, PierBuriedCheck);
        if (FirstSolid(World, High, Start, &Origin, Above, true))
        {
            FHitResult Ceiling;
            bBuried = !FirstSolid(World, Start, High, &Origin, Ceiling, true) || IsLandscapeActor(Ceiling.GetActor());
        }
        FHitResult Hit;
        if (bBuried)
        {
            Ground = float(Local.Z);
        }
        else if (FirstSolid(World, Start, Start - FVector(0, 0, Drop), &Origin, Hit))
        {
            double Lowest = Hit.ImpactPoint.Z;
            const bool bOnBuilding = IsBuildingActor(Hit.GetActor());
            for (const FVector Corner : {Frame.Forward + Frame.Right, Frame.Forward - Frame.Right,
                     -Frame.Forward + Frame.Right, -Frame.Forward - Frame.Right})
            {
                if (bOnBuilding)
                {
                    break;
                }
                const FVector CornerStart = Transform.TransformPosition(Local + Corner * PierPlinthHalfWidth);
                FHitResult CornerHit;
                if (FirstSolid(World, CornerStart, CornerStart - FVector(0, 0, Drop), &Origin, CornerHit) &&
                    CornerHit.ImpactPoint.Z > Hit.ImpactPoint.Z - PierPlinthMaximumStep)
                {
                    Lowest = FMath::Min(Lowest, CornerHit.ImpactPoint.Z);
                }
            }
            Ground = float(Transform.InverseTransformPosition(FVector(Hit.ImpactPoint.X, Hit.ImpactPoint.Y, Lowest)).Z);
        }
        CurrentRoute.PierGround.Add(Ground);
    }

    // Sotto l'impalcato: al centro e sotto i due spigoli del cassone, la cosa più alta entro 4,4 m (fondazioni,
    // terreno, altri viadotti). Il proprio viadotto, i binari e i volumi non contano.
    if (BoxMesh)
    {
        const double BoxHalfBottom = (0.30 * DeckWidth + 40.0) * 0.62;
        const int32 Count = DeckGroundCount(Sampler.Length);
        for (int32 Index = 0; Index < Count; ++Index)
        {
            const double Distance = Sampler.Length * Index / FMath::Max(1, Count - 1);
            const FVector Center = Sampler.Point(Distance);
            const FVector Right = Sampler.Right(Distance);
            float Highest = PierNoGround;
            for (const double Side : {0.0, -1.0, 1.0})
            {
                const FVector Local = Center + Right * (Side * BoxHalfBottom);
                const FVector Start = Transform.TransformPosition(Local + FVector(0, 0, DeckGroundLift));
                const FVector Finish = Transform.TransformPosition(Local - FVector(0, 0, DepthAtPier + 100.0));
                FHitResult Hit;
                if (FirstSolid(World, Start, Finish, &Origin, Hit))
                {
                    const double LocalZ = FMath::Min(Transform.InverseTransformPosition(Hit.ImpactPoint).Z, Center.Z);
                    Highest = FMath::Max(Highest, float(LocalZ));
                }
            }
            CurrentRoute.DeckGround.Add(Highest);
        }
    }
    SanitizeRoute(CurrentRoute);
}

void AStreetRailViaduct::GetClearanceData_Implementation(TArray<FFGClearanceData>& Data) const
{
    Super::GetClearanceData_Implementation(Data);
    if (Route.IsValid())
    {
        Route.MakeClearance(Data, DeckWidth);
    }
}

void AStreetRailViaduct::GetChildDismantleActors_Implementation(TArray<AActor*>& Out) const
{
    Super::GetChildDismantleActors_Implementation(Out);
    for (AFGBuildable* Signal : Signals)
    {
        if (::IsValid(Signal))
        {
            Out.AddUnique(Signal);
        }
    }
    for (AFGBuildableRailroadTrack* Track : Tracks)
    {
        if (::IsValid(Track))
        {
            Out.AddUnique(Track);
        }
    }
}

void AStreetRailViaduct::SpawnTracks()
{
    UWorld* World = GetWorld();
    if (!World || !TrackClass || !Route.IsValid() || !Tracks.IsEmpty())
    {
        return;
    }
    // Come RoadMaker e le prove pubblicate sui tracciati da codice: binario non ruotato (la direzione sta nei
    // punti), ricetta e punti prima di FinishSpawning, collegamenti aggiunti prima di FinishSpawning, così il
    // binario entra nel grafo ferroviario già collegato.
    const FRouteSampler Sampler(Route);
    const FTransform& Transform = GetActorTransform();
    const int32 Count = TrackPieceCount(Sampler.Length);
    TArray<AFGBuildableRailroadTrack*> Own;
    for (const float Offset : TrackOffsets)
    {
        AFGBuildableRailroadTrack* Previous = nullptr;
        for (int32 Index = 0; Index < Count; ++Index)
        {
            const double From = Sampler.Length * Index / Count;
            const double To = Sampler.Length * (Index + 1) / Count;
            const int32 Segments = FMath::Max(1, FMath::CeilToInt((To - From) / TrackPointSpacing));
            const FVector Origin = Transform.TransformPosition(Sampler.OffsetPoint(From, Offset));
            const FTransform TrackTransform(FQuat::Identity, Origin);
            AFGBuildableRailroadTrack* Track = World->SpawnActorDeferred<AFGBuildableRailroadTrack>(TrackClass,
                TrackTransform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
            if (!Track)
            {
                UE_LOG(LogStreetRail, Warning, TEXT("Street Rail: binario non creato."));
                break;
            }
            if (TrackRecipe)
            {
                Track->SetBuiltWithRecipe(TrackRecipe);
            }
            if (TArray<FSplinePointData>* Data = Track->GetMutableSplinePointData())
            {
                Data->Reset();
                const double Step = (To - From) / Segments;
                for (int32 Point = 0; Point <= Segments; ++Point)
                {
                    const double Distance = From + Step * Point;
                    const FVector Location = Transform.TransformPosition(Sampler.OffsetPoint(Distance, Offset)) - Origin;
                    const FVector Tangent = Transform.TransformVector(Sampler.OffsetDerivative(Distance, Offset) * Step);
                    Data->Emplace(Location, Tangent);
                }
            }
            if (Previous)
            {
                Previous->GetConnection(1)->AddConnection(Track->GetConnection(0));
            }
            else
            {
                // Inizio della linea: binario esterno (viadotto o incrocio agganciato, binario vanilla) sullo stesso punto.
                const FVector Backward = -Transform.TransformVector(Sampler.OffsetDerivative(0.0, Offset)).GetSafeNormal();
                if (UFGRailroadTrackConnectionComponent* Match = FindFreeTrackEnd(World, Origin, Backward, Own))
                {
                    Track->GetConnection(0)->AddConnection(Match);
                }
            }
            if (Index == Count - 1)
            {
                const FVector Last = Transform.TransformPosition(Sampler.OffsetPoint(Sampler.Length, Offset));
                const FVector Forward = Transform.TransformVector(Sampler.OffsetDerivative(Sampler.Length, Offset)).GetSafeNormal();
                if (UFGRailroadTrackConnectionComponent* Match = FindFreeTrackEnd(World, Last, Forward, Own))
                {
                    Track->GetConnection(1)->AddConnection(Match);
                }
            }
            Track->FinishSpawning(TrackTransform);
            Tracks.Add(Track);
            Own.Add(Track);
            Previous = Track;
        }
    }
    SpawnSignals();
    FlushNetDormancy();
    ForceNetUpdate();
}

void AStreetRailViaduct::SpawnSignals()
{
    // Doppio binario a senso unico con la guida a destra: il binario a destra (offset positivo) va dalla partenza
    // all'arrivo, quello a sinistra al contrario. A ogni giunto interno un segnale di blocco per binario, rivolto ai
    // treni che arrivano: tratte di al massimo 96 m, più treni in fila sulla stessa linea.
    const int32 Count = Route.IsValid() ? TrackPieceCount(FRouteSampler(Route).Length) : 0;
    if (!BlockSignalClass || TrackOffsets.Num() < 2 || Count < 2 || Tracks.Num() != Count * TrackOffsets.Num())
    {
        return;
    }
    TArray<AFGBuildableRailroadSignal*> Spawned;
    for (int32 Lane = 0; Lane < TrackOffsets.Num(); ++Lane)
    {
        const bool bForward = TrackOffsets[Lane] > 0.0f;
        for (int32 Joint = 1; Joint < Count; ++Joint)
        {
            AFGBuildableRailroadTrack* Before = Tracks[Lane * Count + Joint - 1];
            AFGBuildableRailroadTrack* After = Tracks[Lane * Count + Joint];
            if (!::IsValid(Before) || !::IsValid(After))
            {
                continue;
            }
            UFGRailroadTrackConnectionComponent* Guarded = bForward ? Before->GetConnection(1) : After->GetConnection(0);
            UFGRailroadTrackConnectionComponent* Observed = bForward ? After->GetConnection(0) : Before->GetConnection(1);
            if (AFGBuildableRailroadSignal* Signal = SpawnSignal(GetWorld(), BlockSignalClass, BlockSignalRecipe,
                    Guarded, Observed))
            {
                Signals.Add(Signal);
                Spawned.Add(Signal);
            }
        }
    }
    LogSignalsLater(*this, Spawned);
}

// --------------------------------------------------------------------------------------------- ologramma

AStreetRailHologram::AStreetRailHologram()
{
    if (!GetRootComponent())
    {
        SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("RouteRoot")));
    }
    mSuppressBuildEffect = true;
}

const AStreetRailViaduct* AStreetRailHologram::GetViaductDefaults() const
{
    const TSubclassOf<AActor> BuildClass = GetBuildClass();
    return BuildClass ? Cast<AStreetRailViaduct>(BuildClass->GetDefaultObject()) : nullptr;
}

bool AStreetRailHologram::IsValidHitResult(const FHitResult& Hit) const
{
    if (bRaisingStart || bRaisingEnd)
    {
        return true; // mentre si alza un'estremità conta solo la direzione dello sguardo
    }
    // Ovunque: terreno, rocce, fondazioni, estremità di viadotti e incroci (anche in pendenza).
    if (Hit.bBlockingHit || Super::IsValidHitResult(Hit))
    {
        return true;
    }
    // Mirando al vuoto oltre un'estremità sospesa ci si aggancia lo stesso.
    const AStreetRailViaduct* Defaults = GetViaductDefaults();
    const FVector Start = GetActorLocation();
    FPortMatch Match;
    return Defaults && FindPort(*this, Hit, Defaults->GetDeckWidth(), Match, bStartLocked ? &Start : nullptr) == EPortSearch::Found;
}

void AStreetRailHologram::OnInvalidHitResult()
{
    if (bRaisingStart || bRaisingEnd)
    {
        return;
    }
    bValidStart = false;
    bHasEndGround = false;
    Route.End = FVector::ZeroVector;
    UpdatePreview();
    Super::OnInvalidHitResult();
}

bool AStreetRailHologram::TrySnapToActor(const FHitResult& Hit)
{
    if (bRaisingStart || bRaisingEnd)
    {
        return false;
    }
    const AStreetRailViaduct* Defaults = GetViaductDefaults();
    // Con l'inizio già fissato, la sua estremità non vale come arrivo.
    const FVector Start = GetActorLocation();
    FPortMatch Match;
    if (!Defaults || FindPort(*this, Hit, Defaults->GetDeckWidth(), Match, bStartLocked ? &Start : nullptr) != EPortSearch::Found)
    {
        mSnappedBuilding = nullptr;
        return false;
    }
    const FTransform& Port = Match.Port;
    mSnappedBuilding = Cast<AFGBuildable>(Match.Owner);
    if (bStartLocked)
    {
        UpdateRoute(Port.GetLocation(), Port.Rotator().Yaw + 180.0);
    }
    else
    {
        SetActorLocationAndRotation(Port.GetLocation(), FRotator(0, Port.Rotator().Yaw, 0));
        bValidStart = true;
        UpdateRoute(GetActorLocation() + GetActorForwardVector() * SectionLength, GetActorRotation().Yaw);
        RefreshStartPreview();
    }
    return true;
}

void AStreetRailHologram::SetHologramLocationAndRotation(const FHitResult& Hit)
{
    if (bRaisingStart || bRaisingEnd)
    {
        UpdateRaise(Hit);
        return;
    }
    const AStreetRailViaduct* Defaults = GetViaductDefaults();
    const FVector Start = GetActorLocation();
    FPortMatch NearestPort;
    const bool bWrongWidthEnd = Defaults &&
        FindPort(*this, Hit, Defaults->GetDeckWidth(), NearestPort, bStartLocked ? &Start : nullptr) == EPortSearch::WrongWidth;
    if (!bStartLocked)
    {
        bValidStart = !bWrongWidthEnd && Defaults && Hit.bBlockingHit;
        if (bValidStart)
        {
            // Sulle fondazioni (anche quelle disegnate come istanze) il viadotto prende il loro verso e la loro
            // griglia da 1 m: così resta dritto con i blocchi davanti, dietro e ai lati (0.2.3).
            const AFGBuildableFoundation* Foundation = GetHitFoundation(Hit);
            const FVector Aim = Hit.TraceEnd - Hit.TraceStart;
            const double BaseYaw = Foundation ? Foundation->GetActorRotation().Yaw : FMath::GridSnap(Aim.Rotation().Yaw, 15.0);
            RaiseBaseYaw = BaseYaw;
            const double Yaw = FMath::UnwindDegrees(BaseYaw + FreeStartYaw);
            const FVector Point = Foundation ? SnapToFoundationGrid(*Foundation, Hit.ImpactPoint, FoundationGrid) : FVector(Hit.ImpactPoint);
            SetActorLocationAndRotation(Point + FVector(0, 0, 2), FRotator(0, Yaw, 0));
            UpdateRoute(GetActorLocation() + GetActorForwardVector() * SectionLength, Yaw);
            RefreshStartPreview();
        }
        else
        {
            Route.End = FVector::ZeroVector;
            UpdatePreview();
        }
        return;
    }
    if (bWrongWidthEnd || !Hit.bBlockingHit)
    {
        bHasEndGround = false;
        Route.End = FVector::ZeroVector;
        UpdatePreview();
        return;
    }
    FVector EndPoint = Hit.ImpactPoint;
    if (const AFGBuildableFoundation* Foundation = GetHitFoundation(Hit))
    {
        EndPoint = SnapToFoundationGrid(*Foundation, EndPoint, FoundationGrid);
    }
    // Quasi dritto davanti alla partenza: dritto del tutto (niente pezzi appena storti).
    const FVector Local = GetActorTransform().InverseTransformPosition(EndPoint);
    if (Local.X > 0.0 && FMath::Abs(Local.Y) <= Local.X * FMath::Tan(FMath::DegreesToRadians(StraightSnapDegrees)))
    {
        EndPoint = GetActorTransform().TransformPosition(FVector(Local.X, 0.0, Local.Z));
    }
    EndGround = EndPoint + FVector(0, 0, 2.0);
    bHasEndGround = true;
    AimEnd(ReachableEnd(EndGround));
}

double AStreetRailHologram::ExitYawFor(const FVector& End) const
{
    const double Heading = (End - GetActorLocation()).Rotation().Yaw;
    const double StartYaw = GetActorRotation().Yaw;
    return StartYaw + 2.0 * FMath::FindDeltaAngleDegrees(StartYaw, Heading) + ExitYawOffset;
}

bool AStreetRailHologram::IsRouteValidTo(const FVector& End) const
{
    FStreetRailRoute Test = Route;
    Test.End = GetActorTransform().InverseTransformPosition(End);
    Test.EndYaw = FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, ExitYawFor(End));
    return Test.IsValid();
}

FVector AStreetRailHologram::ReachableEnd(const FVector& Ground) const
{
    if (IsRouteValidTo(Ground))
    {
        return Ground;
    }
    const FVector Level(Ground.X, Ground.Y, FMath::Clamp(GetActorLocation().Z, Ground.Z, Ground.Z + MaximumRaise));
    return IsRouteValidTo(Level) ? Level : Ground;
}

void AStreetRailHologram::AimEnd(const FVector& End)
{
    UpdateRoute(End, ExitYawFor(End));
}

bool AStreetRailHologram::GetPlayerView(FVector& Origin, FRotator& Rotation) const
{
    if (const APawn* Pawn = GetConstructionInstigator())
    {
        if (const AController* Controller = Pawn->GetController())
        {
            Controller->GetPlayerViewPoint(Origin, Rotation);
            return true;
        }
    }
    return false;
}

double AStreetRailHologram::RaiseHeightFromView(const FHitResult& Hit, const FVector& RaiseAnchor) const
{
    FVector Origin = Hit.TraceStart;
    FVector Direction = Hit.TraceEnd - Hit.TraceStart;
    FRotator ViewRotation;
    if (GetPlayerView(Origin, ViewRotation))
    {
        Direction = ViewRotation.Vector();
    }
    const FVector Flat(Direction.X, Direction.Y, 0.0);
    const FVector ToAnchor(RaiseAnchor.X - Origin.X, RaiseAnchor.Y - Origin.Y, 0.0);
    const double FlatSquared = Flat.SizeSquared();
    const double Along = FlatSquared > UE_KINDA_SMALL_NUMBER ? FVector::DotProduct(ToAnchor, Flat) / FlatSquared : -1.0;
    if (Along <= 0.0 || !FMath::IsFinite(Along))
    {
        return RaiseHeight;
    }
    const double Height = Origin.Z + Direction.Z * Along - RaiseAnchor.Z;
    return FMath::Clamp(FMath::GridSnap(Height, RaiseStep), 0.0, MaximumRaise);
}

void AStreetRailHologram::UpdateRaise(const FHitResult& Hit)
{
    const FVector& Anchor = bRaisingStart ? StartGround : EndGround;
    if (bRaiseFrozen)
    {
        FVector Origin;
        FRotator View;
        if (!bRaisingStart || !GetPlayerView(Origin, View) || !View.Equals(RaiseFrozenView, 0.5)
            || FVector::DistSquared(Origin, RaiseFrozenOrigin) > FMath::Square(50.0))
        {
            bRaiseFrozen = false;
        }
    }
    if (!bRaiseFrozen)
    {
        RaiseHeight = RaiseHeightFromView(Hit, Anchor);
    }
    const FVector Point = Anchor + FVector(0.0, 0.0, RaiseHeight);
    if (bRaisingStart)
    {
        const double Yaw = FMath::UnwindDegrees(RaiseBaseYaw + FreeStartYaw);
        SetActorLocationAndRotation(Point, FRotator(0, Yaw, 0));
        UpdateRoute(Point + GetActorForwardVector() * SectionLength, Yaw);
        RefreshStartPreview();
    }
    else
    {
        AimEnd(Point);
    }
}

float AStreetRailHologram::GetBuildGunRangeOverride_Implementation() const
{
    return bStartLocked ? MaximumLength : Super::GetBuildGunRangeOverride_Implementation();
}

void AStreetRailHologram::ScrollRotate(int32 Delta, int32 Step)
{
    if (bStartLocked && !mSnappedBuilding)
    {
        ExitYawOffset = FMath::Clamp(ExitYawOffset + Delta * 5.0, -90.0, 90.0);
    }
    else if (!bStartLocked && !mSnappedBuilding)
    {
        FreeStartYaw = FMath::UnwindDegrees(FreeStartYaw + Delta * 15.0);
    }
}

bool AStreetRailHologram::DoMultiStepPlacement(bool IsRelease)
{
    if (IsRelease)
    {
        return false;
    }
    bRaiseFrozen = false;
    // Quattro clic come Street 32: partenza, altezza della partenza, arrivo, altezza dell'arrivo. Sulle
    // estremità di un viadotto la quota è già data e il passo dell'altezza si salta.
    if (bRaisingEnd || (bStartLocked && mSnappedBuilding))
    {
        bPlacementDone = Route.IsValid();
        return bPlacementDone;
    }
    if (bStartLocked)
    {
        if (!bHasEndGround || Route.End.Size2D() < MinimumLength)
        {
            return false;
        }
        bRaisingEnd = true;
        RaiseHeight = 0.0;
        return false;
    }
    if (bRaisingStart)
    {
        bRaisingStart = false;
        bStartLocked = true;
        bHasEndGround = false;
        return false;
    }
    if (!bValidStart)
    {
        return false;
    }
    bStartWasFree = !mSnappedBuilding;
    StartAnchor = mSnappedBuilding;
    if (!bStartWasFree)
    {
        bStartLocked = true;
        bHasEndGround = false;
        return false;
    }
    bRaisingStart = true;
    StartGround = GetActorLocation();
    RaiseHeight = 0.0;
    return false;
}

void AStreetRailHologram::ResetPlacement()
{
    bRaiseFrozen = false;
    bPlacementDone = false;
    bRaisingStart = false;
    bRaisingEnd = false;
    bStartLocked = false;
    bValidStart = false;
    bHasEndGround = false;
    RaiseHeight = 0.0;
    ExitYawOffset = 0.0;
    StartAnchor = nullptr;
    Route.End = FVector::ZeroVector;
    UpdatePreview();
}

bool AStreetRailHologram::HandleReset()
{
    if (bPlacementDone)
    {
        ResetPlacement();
        return true;
    }
    if (bRaisingEnd)
    {
        bRaisingEnd = false;
        RaiseHeight = 0.0;
        return true;
    }
    if (bStartLocked && bStartWasFree)
    {
        bStartLocked = false;
        bRaisingStart = true;
        bValidStart = true;
        mSnappedBuilding = nullptr;
        bHasEndGround = false;
        ExitYawOffset = 0.0;
        RaiseHeight = GetActorLocation().Z - StartGround.Z;
        bRaiseFrozen = GetPlayerView(RaiseFrozenOrigin, RaiseFrozenView);
        UpdateRoute(GetActorLocation() + GetActorForwardVector() * SectionLength, GetActorRotation().Yaw);
        return true;
    }
    if (bStartLocked || bRaisingStart)
    {
        ResetPlacement();
        return true;
    }
    return Super::HandleReset();
}

bool AStreetRailHologram::IsChanged() const
{
    return bRaisingStart || bStartLocked || Super::IsChanged();
}

void AStreetRailHologram::SetupPendingConstructionHologram(AFGHologram* FromHologram)
{
    Super::SetupPendingConstructionHologram(FromHologram);
    const AStreetRailHologram* Source = Cast<AStreetRailHologram>(FromHologram);
    if (!Route.IsValid() && Source && Source->Route.IsValid())
    {
        Route = Source->Route;
    }
    bStartLocked = true;
    bPlacementDone = true;
    LastPreviewTransform = GetActorTransform();
    RouteClearance.Reset();
    if (const AStreetRailViaduct* Defaults = GetViaductDefaults())
    {
        if (Route.IsValid())
        {
            Route.MakeClearance(RouteClearance, Defaults->GetDeckWidth());
        }
        Defaults->UpdateGeometry(*this, Route, true, Geometry);
    }
    UpdateTrackPreview();
    SetMaterialState(GetHologramMaterialState());
}

void AStreetRailHologram::SerializeConstructMessage(FArchive& Archive, FNetConstructionID Id)
{
    Super::SerializeConstructMessage(Archive, Id);
    Archive << Route.End << Route.EndYaw;
    // Le quote del terreno misurate dal client viaggiano con la posa: il server non rifà la misura.
    Archive << Route.PierGround << Route.DeckGround;
    SanitizeRoute(Route);
    if (Archive.IsLoading())
    {
        bStartLocked = true;
        bPlacementDone = true;
        RouteClearance.Reset();
        const AStreetRailViaduct* Defaults = GetViaductDefaults();
        if (Defaults && Route.IsValid())
        {
            Route.MakeClearance(RouteClearance, Defaults->GetDeckWidth());
        }
    }
}

void AStreetRailHologram::CheckValidFloor()
{
    if (!Route.IsValid() || (!bStartLocked && !bValidStart))
    {
        AddConstructDisqualifier(UFGCDInvalidPlacement::StaticClass());
    }
}

void AStreetRailHologram::ConfigureActor(AFGBuildable* Building) const
{
    Super::ConfigureActor(Building);
    if (AStreetRailViaduct* Viaduct = Cast<AStreetRailViaduct>(Building))
    {
        Viaduct->SetRoute(Route);
        Viaduct->bSpawnTracksOnBeginPlay = true;
    }
}

int32 AStreetRailHologram::GetBaseCostMultiplier() const
{
    if (!Route.IsValid())
    {
        return 1;
    }
    const FRouteSampler Sampler(Route);
    return FMath::Max(1, FMath::CeilToInt(Sampler.Length / SectionLength));
}

TArray<FItemAmount> AStreetRailHologram::GetCost(bool bIncludeChildren) const
{
    // Il viadotto costa per pezzo da 16 m; i segnali di blocco messi ai giunti interni costano come quelli vanilla.
    TArray<FItemAmount> Cost = Super::GetCost(bIncludeChildren);
    if (const AStreetRailViaduct* Defaults = GetViaductDefaults())
    {
        AddRecipeCost(this, Defaults->GetBlockSignalRecipe(), Defaults->GetSignalCount(Route), Cost);
    }
    return Cost;
}

void AStreetRailHologram::GetIgnoredClearanceActors(TSet<AActor*>& IgnoredActors) const
{
    Super::GetIgnoredClearanceActors(IgnoredActors);
    // Al giunto i binari del viadotto o dell'incrocio agganciato arrivano fino all'estremità: non sono un ostacolo.
    CollectRailActors(StartAnchor, IgnoredActors);
    CollectRailActors(mSnappedBuilding, IgnoredActors);
}

void AStreetRailHologram::GetClearanceData(TArray<const FFGClearanceData*>& Data) const
{
    if (bRaisingEnd || bPlacementDone || (bStartLocked && mSnappedBuilding))
    {
        for (const FFGClearanceData& Box : RouteClearance)
        {
            Data.Add(&Box);
        }
    }
}

void AStreetRailHologram::SetMaterialState(EHologramMaterialState State)
{
    Super::SetMaterialState(State);
    const int32 Stencil = GetStencilForHologramMaterialState(State);
    for (const TArray<TObjectPtr<USplineMeshComponent>>* Pieces : {&Geometry.DeckPieces, &Geometry.BoxPieces, &Geometry.TrackPieces})
    {
        for (USplineMeshComponent* Piece : *Pieces)
        {
            Piece->SetCustomDepthStencilValue(Stencil);
        }
    }
    for (UStaticMeshComponent* Component : Geometry.Meshes)
    {
        Component->SetCustomDepthStencilValue(Stencil);
    }
}

void AStreetRailHologram::UpdateRoute(const FVector& End, double WorldYaw)
{
    const FVector LocalEnd = GetActorTransform().InverseTransformPosition(End);
    const float LocalYaw = FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, WorldYaw);
    if (!Route.End.Equals(LocalEnd, 0.05) || !FMath::IsNearlyEqual(Route.EndYaw, LocalYaw, 0.01f))
    {
        Route.End = LocalEnd;
        Route.EndYaw = LocalYaw;
        UpdatePreview();
    }
}

void AStreetRailHologram::RefreshStartPreview()
{
    if (!GetActorLocation().Equals(LastPreviewTransform.GetLocation(), 1.0) ||
        !FMath::IsNearlyZero(FRotator::NormalizeAxis(GetActorRotation().Yaw - LastPreviewTransform.Rotator().Yaw), 0.1))
    {
        UpdatePreview();
    }
}

void AStreetRailHologram::UpdateTrackPreview()
{
    // Anteprima dei binari: la mesh vera del binario vanilla, stirata lungo le linee dei binari.
    const AStreetRailViaduct* Defaults = GetViaductDefaults();
    const AFGBuildableRailroadTrack* Track = Defaults && Defaults->TrackClass
        ? Defaults->TrackClass->GetDefaultObject<AFGBuildableRailroadTrack>() : nullptr;
    UStaticMesh* Mesh = Track ? Track->GetSplineMesh() : nullptr;
    const double MeshLength = Track ? FMath::Max<double>(Track->GetMeshLength(), 100.0) : 1200.0;
    int32 PieceIndex = 0;
    if (Mesh && Route.IsValid())
    {
        const FRouteSampler Sampler(Route);
        const int32 Count = FMath::Max(1, FMath::RoundToInt(Sampler.Length / MeshLength));
        const double Step = Sampler.Length / Count;
        for (const float Offset : Defaults->GetTrackOffsets())
        {
            for (int32 Index = 0; Index < Count; ++Index)
            {
                const double From = Step * Index;
                const double To = Step * (Index + 1);
                USplineMeshComponent* Piece = SplinePiece(*this, Geometry.TrackPieces, PieceIndex++, Mesh, true, false, TEXT("StreetRailTrackPreview"));
                Piece->SetStartAndEnd(Sampler.OffsetPoint(From, Offset), Sampler.OffsetDerivative(From, Offset) * Step,
                    Sampler.OffsetPoint(To, Offset), Sampler.OffsetDerivative(To, Offset) * Step, false);
                FinishPiece(Piece);
            }
        }
    }
    TrimPieces(Geometry.TrackPieces, PieceIndex);
}

void AStreetRailHologram::UpdatePreview()
{
    LastPreviewTransform = GetActorTransform();
    RouteClearance.Reset();
    if (const AStreetRailViaduct* Defaults = GetViaductDefaults())
    {
        if (Route.IsValid())
        {
            Route.MakeClearance(RouteClearance, Defaults->GetDeckWidth());
        }
        if (IsLocalHologram())
        {
            Defaults->MeasureGround(*this, Route);
        }
        Defaults->UpdateGeometry(*this, Route, true, Geometry);
    }
    UpdateTrackPreview();
    SetMaterialState(GetHologramMaterialState());
}
