#include "Inventory.h"

#include "GameFramework/Actor.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Net/UnrealNetwork.h"

UInventory::UInventory()
{
    SetIsReplicatedByDefault(true);
}

void UInventory::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME_CONDITION(UInventory, ReplicatedInventoryState, COND_OwnerOnly);
}

void UInventory::UpdateReplicatedInventoryState()
{
    if (GetOwner() && GetOwner()->HasAuthority())
    {
        ReplicatedInventoryState.Weapons = Weapons;
        ReplicatedInventoryState.InventoryIndex = InventoryIndex;
    }
}

void UInventory::OnRep_InventoryState()
{
    for (const FWeaponStruct& Item : ReplicatedInventoryState.Weapons)
    {
        const FWeaponStruct* Previous = Weapons.FindByPredicate(
            [&Item](const FWeaponStruct& Existing) { return Existing.Id == Item.Id; });
        if (!Previous || Item.Quantity > Previous->Quantity)
        {
            UKismetSystemLibrary::PrintString(this,
                FString(Previous ? TEXT("Updated   ") : TEXT("Picked  ")) + Item.Name,
                true, true, FLinearColor(0.0f, 0.66f, 1.0f, 1.0f), 2.0f, NAME_None);
        }
    }

    Weapons = ReplicatedInventoryState.Weapons;
    InventoryIndex = ReplicatedInventoryState.InventoryIndex;
    MaxInventorySize = Weapons.Num();
    if (!Weapons.IsEmpty())
    {
        UpdateCurrentWeapon.Broadcast();
    }
    WeaponChanged.Broadcast();
}

void UInventory::BeginPlay()
{
    Super::BeginPlay();
    if (GetOwner() && GetOwner()->HasAuthority())
    {
        InventoryIndex = 0;
        UpdateReplicatedInventoryState();
    }
}

void UInventory::AddItem(const FWeaponStruct& NewItem)
{
    bFoundItem = false;
    for (FWeaponStruct& ExistingItem : Weapons)
    {
        if (ExistingItem.Id == NewItem.Id)
        {
            ExistingItem.Quantity += NewItem.Quantity;
            bFoundItem = true;
            break;
        }
    }

    if (bFoundItem)
    {
        UKismetSystemLibrary::PrintString(this,
            FString(TEXT("Updated   ")) + NewItem.Name,
            true, true, FLinearColor(0.0f, 0.66f, 1.0f, 1.0f), 2.0f, NAME_None);
    }
    else
    {
        Weapons.Add(NewItem);
        MaxInventorySize = Weapons.Num();
        UKismetSystemLibrary::PrintString(this,
            FString(TEXT("Picked  ")) + NewItem.Name,
            true, true, FLinearColor(0.0f, 0.66f, 1.0f, 1.0f), 2.0f, NAME_None);
    }

    UpdateReplicatedInventoryState();
    UpdateCurrentWeapon.Broadcast();
    WeaponChanged.Broadcast();
    bFoundItem = false;
}

void UInventory::CycleInventoryAscending()
{
    ++InventoryIndex;
    if (InventoryIndex >= MaxInventorySize)
    {
        InventoryIndex = 0;
    }

    UpdateReplicatedInventoryState();
    WeaponChanged.Broadcast();
}

void UInventory::CycleInventoryDescending()
{
    --InventoryIndex;
    if (InventoryIndex < 0)
    {
        InventoryIndex = MaxInventorySize > 0 ? MaxInventorySize - 1 : 0;
    }

    UpdateReplicatedInventoryState();
    WeaponChanged.Broadcast();
}

void UInventory::SubtractItem()
{
    if (!Weapons.IsValidIndex(InventoryIndex))
    {
        UE_LOG(LogTemp, Warning, TEXT("Cannot subtract an item from an invalid inventory index."));
        return;
    }

    FWeaponStruct& SelectedItem = Weapons[InventoryIndex];
    --SelectedItem.Quantity;
    if (SelectedItem.Quantity > 0)
    {
        UpdateReplicatedInventoryState();
        return;
    }

    Weapons.RemoveAt(InventoryIndex);
    MaxInventorySize = Weapons.Num();
    InventoryIndex = 0;
    UpdateReplicatedInventoryState();
}
