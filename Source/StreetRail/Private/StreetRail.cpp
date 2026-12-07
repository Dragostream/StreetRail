#include "StreetRail.h"

#include "FGRecipeManager.h"
#include "FGSchematicManager.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, StreetRail)

UStreetRailSchematic::UStreetRailSchematic()
{
    mType = ESchematicType::EST_Milestone;
    mTechTier = 2;
    mTimeToComplete = 1.0f;
    ViaductUnlock = CreateDefaultSubobject<UStreetRailRecipeUnlock>(TEXT("ViaductUnlock"));
    mUnlocks.Add(ViaductUnlock);
}

void UStreetRailSchematic::InitializeUnlock()
{
    ViaductUnlock->SetRecipes(ViaductRecipes);
}

UStreetRailWorldModule::UStreetRailWorldModule()
{
    bRootModule = true;
}

void UStreetRailWorldModule::DispatchLifecycleEvent(ELifecyclePhase Phase)
{
    if (Phase == ELifecyclePhase::INITIALIZATION)
    {
        for (const TSubclassOf<UFGSchematic>& Schematic : mSchematics)
        {
            if (UStreetRailSchematic* Viaducts = Schematic ? Cast<UStreetRailSchematic>(Schematic->GetDefaultObject()) : nullptr)
            {
                Viaducts->InitializeUnlock();
            }
        }
    }
    Super::DispatchLifecycleEvent(Phase);
    // Le ricette di un traguardo già sbloccato vanno rimesse a disposizione quando la mod si aggiorna
    // (stessa logica di Street 32 e Street 16).
    if (Phase == ELifecyclePhase::POST_INITIALIZATION && GetWorld()->GetNetMode() != NM_Client)
    {
        AFGSchematicManager* Schematics = AFGSchematicManager::Get(GetWorld());
        AFGRecipeManager* Recipes = AFGRecipeManager::Get(GetWorld());
        if (Schematics && Recipes)
        {
            for (const TSubclassOf<UFGSchematic>& Schematic : mSchematics)
            {
                const UStreetRailSchematic* Viaducts = Schematic
                    ? Cast<UStreetRailSchematic>(Schematic->GetDefaultObject()) : nullptr;
                if (Viaducts && Schematics->IsSchematicPurchased(Schematic))
                {
                    Recipes->AddAvailableRecipes(Viaducts->GetViaductRecipes());
                }
            }
        }
    }
}
