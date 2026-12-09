#if WITH_DEV_AUTOMATION_TESTS

#include "../Inventory.h"

#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Misc/AutomationTest.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryFlowTest, "Motorbreath.Inventory.AddCycleSubtract",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryFlowTest::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World))
    {
        return false;
    }

    AActor* Owner = World->SpawnActor<AActor>();
    UInventory* Inventory = Owner ? NewObject<UInventory>(Owner) : nullptr;
    if (Inventory)
    {
        Owner->AddInstanceComponent(Inventory);
        Inventory->RegisterComponent();
    }
    if (!TestNotNull(TEXT("Inventory component"), Inventory))
    {
        World->DestroyWorld(false);
        return false;
    }

    FWeaponStruct FirstItem;
    FirstItem.Id = 1;
    FirstItem.Name = TEXT("First");
    FirstItem.Quantity = 2;
    FirstItem.Weapon = APawn::StaticClass();
    Inventory->AddItem(FirstItem);
    TestEqual(TEXT("First item is inserted"), Inventory->Weapons.Num(), 1);
    TestEqual(TEXT("Inventory size follows the array"), Inventory->MaxInventorySize, 1);
    if (Inventory->Weapons.IsEmpty())
    {
        World->DestroyWorld(false);
        return false;
    }

    FWeaponStruct DuplicateItem = FirstItem;
    DuplicateItem.Name = TEXT("Duplicate");
    DuplicateItem.Quantity = 3;
    Inventory->AddItem(DuplicateItem);
    TestEqual(TEXT("Matching IDs stack into one slot"), Inventory->Weapons.Num(), 1);
    TestEqual(TEXT("Stacked quantity is combined"), Inventory->Weapons[0].Quantity, 5);
    TestEqual(TEXT("Existing item metadata is retained"), Inventory->Weapons[0].Name, FirstItem.Name);
    TestFalse(TEXT("AddItem resets its found-item state"), Inventory->bFoundItem);

    FWeaponStruct SecondItem = FirstItem;
    SecondItem.Id = 2;
    SecondItem.Name = TEXT("Second");
    SecondItem.Quantity = 1;
    Inventory->AddItem(SecondItem);
    TestEqual(TEXT("Different IDs create separate slots"), Inventory->Weapons.Num(), 2);

    Inventory->CycleInventoryAscending();
    TestEqual(TEXT("Ascending selection advances"), Inventory->InventoryIndex, 1);
    Inventory->CycleInventoryAscending();
    TestEqual(TEXT("Ascending selection wraps"), Inventory->InventoryIndex, 0);
    Inventory->CycleInventoryDescending();
    TestEqual(TEXT("Descending selection wraps"), Inventory->InventoryIndex, 1);

    Inventory->InventoryIndex = 0;
    Inventory->SubtractItem();
    TestEqual(TEXT("SubtractItem decrements a nonempty stack"), Inventory->Weapons[0].Quantity, 4);
    Inventory->Weapons[0].Quantity = 1;
    Inventory->SubtractItem();
    TestEqual(TEXT("An exhausted item is removed"), Inventory->Weapons.Num(), 1);
    TestEqual(TEXT("Inventory size updates after removal"), Inventory->MaxInventorySize, 1);
    TestEqual(TEXT("Selection resets after removal"), Inventory->InventoryIndex, 0);

    Inventory->Weapons[0].Quantity = 1;
    Inventory->SubtractItem();
    TestEqual(TEXT("Removing the last item empties the inventory"), Inventory->Weapons.Num(), 0);
    TestEqual(TEXT("Empty inventory size is zero"), Inventory->MaxInventorySize, 0);
    Inventory->CycleInventoryDescending();
    TestEqual(TEXT("Descending an empty inventory keeps index valid"), Inventory->InventoryIndex, 0);
    Inventory->CycleInventoryAscending();
    TestEqual(TEXT("Ascending an empty inventory keeps index valid"), Inventory->InventoryIndex, 0);

    FStructProperty* ReplicatedStateProperty = FindFProperty<FStructProperty>(
        UInventory::StaticClass(), TEXT("ReplicatedInventoryState"));
    UFunction* OnRepInventoryState = Inventory->FindFunction(TEXT("OnRep_InventoryState"));
    if (!TestNotNull(TEXT("Replicated inventory state"), ReplicatedStateProperty) ||
        !TestNotNull(TEXT("Inventory replication callback"), OnRepInventoryState))
    {
        World->DestroyWorld(false);
        return false;
    }

    FReplicatedInventoryState* ReplicatedState =
        ReplicatedStateProperty->ContainerPtrToValuePtr<FReplicatedInventoryState>(Inventory);
    Inventory->AddItem(FirstItem);
    Inventory->SubtractItem();
    if (TestEqual(TEXT("Server publishes the remaining stack"), ReplicatedState->Weapons.Num(), 1))
    {
        TestEqual(TEXT("Server publishes consumed quantity"), ReplicatedState->Weapons[0].Quantity, 1);
    }
    Inventory->SubtractItem();
    TestTrue(TEXT("Server publishes removal of the last item"), ReplicatedState->Weapons.IsEmpty());

    ReplicatedState->Weapons = {FirstItem, SecondItem};
    ReplicatedState->Weapons[1].Quantity = 3;
    ReplicatedState->InventoryIndex = 1;
    Inventory->ProcessEvent(OnRepInventoryState, nullptr);
    TestEqual(TEXT("Replicated inventory applies both items"), Inventory->Weapons.Num(), 2);
    TestEqual(TEXT("Replicated selection is applied"), Inventory->InventoryIndex, 1);
    TestEqual(TEXT("Replicated inventory size follows the array"), Inventory->MaxInventorySize, 2);

    ReplicatedState->Weapons[1].Quantity = 2;
    Inventory->ProcessEvent(OnRepInventoryState, nullptr);
    if (TestEqual(TEXT("Replicated update retains both items"), Inventory->Weapons.Num(), 2))
    {
        TestEqual(TEXT("Replicated consumption updates quantity"), Inventory->Weapons[1].Quantity, 2);
    }
    ReplicatedState->Weapons.RemoveAt(1);
    ReplicatedState->InventoryIndex = 0;
    Inventory->ProcessEvent(OnRepInventoryState, nullptr);
    TestEqual(TEXT("Exhausted replicated item is removed"), Inventory->Weapons.Num(), 1);
    TestEqual(TEXT("Selection returns to the remaining item"), Inventory->InventoryIndex, 0);

    ReplicatedState->Weapons.Empty();
    ReplicatedState->InventoryIndex = 0;
    Inventory->ProcessEvent(OnRepInventoryState, nullptr);
    TestTrue(TEXT("Replicated removal empties the inventory"), Inventory->Weapons.IsEmpty());
    TestEqual(TEXT("Replicated removal resets inventory size"), Inventory->MaxInventorySize, 0);

    World->DestroyWorld(false);
    return true;
}

#endif
