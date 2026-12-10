#include "HealPickup.h"

#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Materials/MaterialInterface.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "PhysicsVehicle.h"
#include "UObject/ConstructorHelpers.h"

AHealPickup::AHealPickup()
{
    PrimaryActorTick.bCanEverTick = true;

    CollisionBox->SetCapsuleSize(350.0f, 350.0f);
    CollisionBox->SetCollisionProfileName(TEXT("OverlapAll"));
    CollisionBox->SetGenerateOverlapEvents(true);
    CollisionBox->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    static ConstructorHelpers::FObjectFinder<UNiagaraSystem> PickupEffectFinder(
        TEXT("/Niagara/DefaultAssets/Templates/Systems/RadialBurst.RadialBurst"));
    if (PickupEffectFinder.Succeeded())
    {
        PickupEffect = PickupEffectFinder.Object;
    }

    StaticMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("StaticMesh"));
    StaticMesh->SetupAttachment(CollisionBox);
    StaticMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void AHealPickup::ConfigureMesh(UStaticMesh* Mesh, UMaterialInterface* Material, double Scale)
{
    StaticMesh->SetRelativeLocation(FVector(0.0, 0.0, 50.0));
    StaticMesh->SetRelativeScale3D(FVector(Scale));

    if (Mesh)
    {
        StaticMesh->SetStaticMesh(Mesh);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("Could not load the heal pickup mesh."));
    }
    if (Material)
    {
        StaticMesh->SetMaterial(0, Material);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("Could not load the heal pickup material."));
    }
}

void AHealPickup::BeginPlay()
{
    Super::BeginPlay();

    if (!CollisionBox)
    {
        UE_LOG(LogTemp, Error, TEXT("%s has no inherited collision capsule."), *GetName());
        return;
    }
    CollisionBox->OnComponentBeginOverlap.AddUniqueDynamic(this, &AHealPickup::OnCollisionBoxBeginOverlap);

    // Only the server places the kit; the result reaches clients through replicated movement.
    if (!HasAuthority() || !GetWorld())
    {
        return;
    }

    const FVector Start = GetActorLocation() + FVector(0.0, 0.0, 50.0);
    TArray<AActor*> ActorsToIgnore;
    ActorsToIgnore.Add(this);
    const TArray<TEnumAsByte<EObjectTypeQuery>> ObjectTypes = {
        UEngineTypes::ConvertToObjectType(ECC_WorldStatic),
        UEngineTypes::ConvertToObjectType(ECC_WorldDynamic)
    };
    FHitResult Hit;
    const bool bHit = UKismetSystemLibrary::LineTraceSingleForObjects(
        this, Start, Start + FVector(0.0, 0.0, -500.0), ObjectTypes, true, ActorsToIgnore,
        EDrawDebugTrace::None, Hit, true);
    if (bHit && Hit.bBlockingHit)
    {
        SetActorLocationAndRotation(Hit.ImpactPoint, UKismetMathLibrary::MakeRotFromZ(Hit.ImpactNormal),
            false, nullptr, ETeleportType::None);
    }
}

void AHealPickup::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (IsActorBeingDestroyed() || bCollected)
    {
        return;
    }

    bReady = Timer > MaxSpawnTimeWait;
    if (CollisionBox)
    {
        if (bReady)
        {
            CollisionBox->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        }
        else
        {
            CollisionBox->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        }
    }
}

void AHealPickup::OnCollisionBoxBeginOverlap(UPrimitiveComponent*, AActor* OtherActor,
    UPrimitiveComponent*, int32, bool, const FHitResult&)
{
    if (!HasAuthority() || !bReady || bCollected)
    {
        return;
    }

    APhysicsVehicle* Vehicle = Cast<APhysicsVehicle>(OtherActor);
    if (!Vehicle || Vehicle->IsDead())
    {
        return;
    }

    bCollected = true;
    bReady = false;
    CauseDamage(Vehicle);
    Multicast_PlayPickupEffect();
    // A short lifespan lets the multicast reach clients before the actor is destroyed.
    SetLifeSpan(0.5f);
}

void AHealPickup::Multicast_PlayPickupEffect_Implementation()
{
    bCollected = true;
    SetActorEnableCollision(false);
    SetActorHiddenInGame(true);

    if (PickupEffect && StaticMesh)
    {
        UNiagaraFunctionLibrary::SpawnSystemAtLocation(
            this, PickupEffect, StaticMesh->GetComponentLocation(), StaticMesh->GetComponentRotation(),
            FVector(10.0f, 10.0f, 20.0f), true, true, ENCPoolMethod::None, true);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("%s has no pickup effect or mesh."), *GetName());
    }
}
