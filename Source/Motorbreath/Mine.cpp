#include "Mine.h"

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
#include "ImpulseBlast.h"
#include "UObject/ConstructorHelpers.h"

AMine::AMine()
{
    PrimaryActorTick.bCanEverTick = true;
    Damage = 30.0;

    CollisionBox->SetCollisionProfileName(TEXT("BlockAllDynamic"));
    CollisionBox->SetNotifyRigidBodyCollision(true);
    CollisionBox->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    StaticMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("StaticMesh"));
    StaticMesh->SetupAttachment(CollisionBox);
    StaticMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    // The capsule is lifted by its half height on placement, so the mesh drops back onto the ground.
    StaticMesh->SetRelativeLocation(FVector(0.0, 0.0, -CollisionBox->GetUnscaledCapsuleHalfHeight()));

    static ConstructorHelpers::FObjectFinder<UStaticMesh> MineMesh(
        TEXT("/ControlRig/Controls/ControlRig_Hexagon_solid.ControlRig_Hexagon_solid"));
    if (MineMesh.Succeeded())
    {
        StaticMesh->SetStaticMesh(MineMesh.Object);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("Could not load the mine static mesh."));
    }

    static ConstructorHelpers::FObjectFinder<UMaterialInterface> MineMaterial(
        TEXT("/DatasmithContent/Materials/FBXImporter/VRED/Chrome.Chrome"));
    if (MineMaterial.Succeeded())
    {
        StaticMesh->SetMaterial(0, MineMaterial.Object);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("Could not load the mine material."));
    }
}

void AMine::BeginPlay()
{
    Super::BeginPlay();

    if (CollisionBox)
    {
        CollisionBox->OnComponentHit.AddUniqueDynamic(this, &AMine::OnCollisionBoxHit);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("%s has no inherited collision capsule."), *GetName());
        return;
    }

    if (!StaticMesh)
    {
        UE_LOG(LogTemp, Error, TEXT("%s has no static mesh for its ground trace."), *GetName());
        return;
    }

    // The visibility channel misses meshes without visibility collision (e.g. streets), so trace world objects by type.
    const FVector Start = GetActorLocation();
    FHitResult Hit;
    TArray<AActor*> ActorsToIgnore;
    ActorsToIgnore.Add(this);
    if (AActor* InstigatorActor = GetInstigator())
    {
        ActorsToIgnore.Add(InstigatorActor);
    }
    const TArray<TEnumAsByte<EObjectTypeQuery>> ObjectTypes = {
        UEngineTypes::ConvertToObjectType(ECC_WorldStatic),
        UEngineTypes::ConvertToObjectType(ECC_WorldDynamic)
    };
    const bool bHit = UKismetSystemLibrary::LineTraceSingleForObjects(
        this, Start, Start + FVector(0.0, 0.0, -1000.0),
        ObjectTypes, true, ActorsToIgnore,
        EDrawDebugTrace::ForOneFrame, Hit, true);
    if (!bHit || !Hit.bBlockingHit)
    {
        UE_LOG(LogTemp, Warning, TEXT("%s ground trace missed; keeping its spawn location %s."),
            *GetName(), *GetActorLocation().ToString());
        return;
    }
    SetActorLocationAndRotation(
        Hit.ImpactPoint + Hit.ImpactNormal * CollisionBox->GetScaledCapsuleHalfHeight(),
        UKismetMathLibrary::MakeRotFromZ(Hit.ImpactNormal),
        false, nullptr, ETeleportType::None);
}

void AMine::NotifyActorBeginOverlap(AActor* OtherActor)
{
    Super::NotifyActorBeginOverlap(OtherActor);
}

void AMine::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (IsActorBeingDestroyed() || bExploded)
    {
        return;
    }

    if (Timer > MaxSpawnTimeWait)
    {
        bReady = true;
        if (CollisionBox)
        {
            CollisionBox->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
        }
    }
    else
    {
        bReady = false;
        if (CollisionBox)
        {
            CollisionBox->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        }
    }

}

void AMine::OnCollisionBoxHit(UPrimitiveComponent*, AActor* OtherActor,
    UPrimitiveComponent*, FVector, const FHitResult&)
{
    if (!HasAuthority() || !bReady || bExploded)
    {
        return;
    }

    APhysicsVehicle* Vehicle = Cast<APhysicsVehicle>(OtherActor);
    if (!Vehicle)
    {
        return;
    }

    bExploded = true;
    bReady = false;
    CauseDamage(Vehicle);
    Multicast_Explode();
    // A short lifespan lets the multicast reach clients before the actor is destroyed.
    SetLifeSpan(0.5f);
}

void AMine::Multicast_Explode_Implementation()
{
    bExploded = true;
    SetActorEnableCollision(false);
    SetActorHiddenInGame(true);

    UNiagaraSystem* ExplosionSystem = LoadObject<UNiagaraSystem>(nullptr, TEXT("/Game/VFX/NS_Explosion.NS_Explosion"));
    const FVector MeshLocation = StaticMesh ? StaticMesh->GetComponentLocation() : GetActorLocation();
    const FRotator MeshRotation = StaticMesh ? StaticMesh->GetComponentRotation() : GetActorRotation();

    if (ExplosionSystem)
    {
        UNiagaraFunctionLibrary::SpawnSystemAtLocation(
            this, ExplosionSystem, MeshLocation, MeshRotation, FVector(10.0f), true, true,
            ENCPoolMethod::None, true);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("Could not load the mine explosion Niagara system."));
    }

    UNiagaraSystem* FragsSystem = LoadObject<UNiagaraSystem>(nullptr, TEXT("/Game/VFX/NS_TriangleFragsBig.NS_TriangleFragsBig"));
    if (FragsSystem)
    {
        UNiagaraFunctionLibrary::SpawnSystemAtLocation(
            this, FragsSystem, MeshLocation, MeshRotation, FVector::OneVector, true, true,
            ENCPoolMethod::None, true);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("Could not load the mine fragments Niagara system."));
    }

    UClass* BlastClass = LoadClass<AActor>(
        nullptr, TEXT("/Game/Blueprints/DamageActors/AreaDamage/BP_ImpulseBlast.BP_ImpulseBlast_C"));
    if (!BlastClass)
    {
        UE_LOG(LogTemp, Error, TEXT("Could not load the impulse blast Blueprint class."));
    }
    else if (!GetWorld())
    {
        UE_LOG(LogTemp, Error, TEXT("Cannot spawn the impulse blast without a world."));
    }
    else
    {
        const FTransform SpawnTransform = CollisionBox ? CollisionBox->GetComponentTransform() : GetActorTransform();

        AActor* Blast = GetWorld()->SpawnActorDeferred<AActor>(
            BlastClass, SpawnTransform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::Undefined);
        if (Blast)
        {
            // Every machine spawns its own blast, because each client simulates its own vehicle.
            Blast->SetReplicates(false);
            const bool bConfigured = AImpulseBlast::ConfigureSpawnedBlast(Blast, 5000.0, 5.0);
            if (!bConfigured)
            {
                UE_LOG(LogTemp, Error, TEXT("Could not configure the spawned impulse blast."));
            }
            Blast->FinishSpawning(SpawnTransform);
            if (!bConfigured)
            {
                Blast->Destroy();
            }
        }
        else
        {
            UE_LOG(LogTemp, Error, TEXT("Failed to spawn the impulse blast."));
        }
    }
}