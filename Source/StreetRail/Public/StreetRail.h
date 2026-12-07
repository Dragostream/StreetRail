#pragma once

#include "FGRecipe.h"
#include "FGSchematic.h"
#include "Module/GameWorldModule.h"
#include "Resources/FGBuildingDescriptor.h"
#include "Unlocks/FGUnlockRecipe.h"
#include "StreetRail.generated.h"

// Street Rail: viadotti ferroviari flessibili che portano i binari veri del gioco. Classi proprie, nessuna
// dipendenza da Street 32 o Street 16.

UCLASS(Blueprintable)
class STREETRAIL_API UStreetRailDescriptor : public UFGBuildingDescriptor
{
    GENERATED_BODY()
};

UCLASS(Blueprintable)
class STREETRAIL_API UStreetRailRecipe : public UFGRecipe
{
    GENERATED_BODY()
};

UCLASS()
class STREETRAIL_API UStreetRailRecipeUnlock : public UFGUnlockRecipe
{
    GENERATED_BODY()

public:
    void SetRecipes(const TArray<TSubclassOf<UFGRecipe>>& Recipes) { mRecipes = Recipes; }
};

UCLASS(Blueprintable)
class STREETRAIL_API UStreetRailSchematic : public UFGSchematic
{
    GENERATED_BODY()

public:
    UStreetRailSchematic();
    void InitializeUnlock();
    const TArray<TSubclassOf<UFGRecipe>>& GetViaductRecipes() const { return ViaductRecipes; }

protected:
    UPROPERTY(EditDefaultsOnly, Category="Street Rail")
    TArray<TSubclassOf<UFGRecipe>> ViaductRecipes;

private:
    UPROPERTY(Instanced)
    TObjectPtr<UStreetRailRecipeUnlock> ViaductUnlock;
};

UCLASS(Abstract, Blueprintable)
class STREETRAIL_API UStreetRailWorldModule : public UGameWorldModule
{
    GENERATED_BODY()

public:
    UStreetRailWorldModule();
    virtual void DispatchLifecycleEvent(ELifecyclePhase Phase) override;
};
