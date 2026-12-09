#include "Bullet.h"

#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "UObject/ConstructorHelpers.h"

static TAutoConsoleVariable<int32> CVarBulletDiagnostics(
    TEXT("motorbreath.BulletDiagnostics"), 0,
    TEXT("Log bullet lifecycle and bullet/missile meshes for multiplayer diagnosis."));

ABullet::ABullet()
{
    Damage = 2.0;
    StaticMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("StaticMesh"));
    StaticMesh->SetupAttachment(CollisionBox);
    StaticMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    CollisionBox->InitCapsuleSize(12.0f, 12.0f);
    CollisionBox->SetCollisionProfileName(TEXT("BlockAll"));

    ProjectileMovement = CreateDefaultSubobject<UProjectileMovementComponent>(TEXT("ProjectileMovement"));
    ProjectileMovement->SetUpdatedComponent(CollisionBox);
    ProjectileMovement->InitialSpeed = 20000.0f;
    ProjectileMovement->MaxSpeed = 0.0f;
    ProjectileMovement->ProjectileGravityScale = 0.0f;
    ProjectileMovement->bRotationFollowsVelocity = false;
    ProjectileMovement->bInitialVelocityInLocalSpace = true;

    static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(
        TEXT("/Engine/EngineMeshes/Sphere.Sphere"));
    if (SphereFinder.Succeeded())
    {
        StaticMesh->SetStaticMesh(SphereFinder.Object);
    }
    static ConstructorHelpers::FObjectFinder<UMaterialInterface> MaterialFinder(
        TEXT("/Engine/EngineMaterials/EmissiveMeshMaterial.EmissiveMeshMaterial"));
    if (MaterialFinder.Succeeded())
    {
        StaticMesh->SetMaterial(0, MaterialFinder.Object);
    }

    static ConstructorHelpers::FObjectFinder<UNiagaraSystem> HitEffectFinder(
        TEXT("/Game/VFX/NS_BulletHit.NS_BulletHit"));
    if (HitEffectFinder.Succeeded())
    {
        HitEffect = HitEffectFinder.Object;
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("Could not load the bullet hit Niagara system."));
    }
}

void ABullet::BeginPlay()
{
    Super::BeginPlay();

    if (StaticMesh)
    {
        StaticMesh->SetWorldScale3D(FVector(0.05f, 0.05f, 0.5f));
    }

    if (CollisionBox)
    {
        CollisionBox->OnComponentHit.AddUniqueDynamic(this, &ABullet::OnCollisionBoxHit);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("%s has no inherited collision capsule."), *GetName());
    }

    if (CVarBulletDiagnostics.GetValueOnGameThread() != 0)
    {
        UE_LOG(LogTemp, Log, TEXT("BulletDiagnostics BeginPlay: actor=%s class=%s role=%d predicted=%d replicated=%d movementReplicated=%d location=%s scale=%s velocity=%s"),
            *GetName(), *GetNameSafe(GetClass()), static_cast<int32>(GetLocalRole()),
            IsPredictedVisual(), GetIsReplicated(), IsReplicatingMovement(), *GetActorLocation().ToString(),
            *GetActorScale3D().ToString(), *ProjectileMovement->Velocity.ToString());
    }
}

void ABullet::OnCollisionBoxHit(UPrimitiveComponent*, AActor* OtherActor,
    UPrimitiveComponent* OtherComp, FVector, const FHitResult&)
{
    if (CVarBulletDiagnostics.GetValueOnGameThread() != 0)
    {
        UE_LOG(LogTemp, Log, TEXT("BulletDiagnostics Hit: actor=%s role=%d age=%.3f other=%s component=%s location=%s velocity=%s"),
            *GetName(), static_cast<int32>(GetLocalRole()), GetGameTimeSinceCreation(),
            *GetNameSafe(OtherActor), *GetNameSafe(OtherComp), *GetActorLocation().ToString(),
            *ProjectileMovement->Velocity.ToString());
    }

    // Clients must not destroy the replicated bullet; they play the impact when the server's destroy arrives.
    if (!HasAuthority())
    {
        return;
    }

    CauseDamage(OtherActor);
    DestroySelf();
}

void ABullet::Destroyed()
{
    if (CVarBulletDiagnostics.GetValueOnGameThread() != 0)
    {
        UE_LOG(LogTemp, Log, TEXT("BulletDiagnostics Destroyed: actor=%s role=%d age=%.3f location=%s velocity=%s"),
            *GetName(), static_cast<int32>(GetLocalRole()), GetGameTimeSinceCreation(),
            *GetActorLocation().ToString(), *ProjectileMovement->Velocity.ToString());
    }

    if (!IsPredictedVisual() && HitEffect && GetWorld() && !GetWorld()->bIsTearingDown)
    {
        const FVector SpawnLocation = StaticMesh
            ? StaticMesh->GetComponentLocation()
            : GetActorLocation();
        const FRotator SpawnRotation = CollisionBox
            ? CollisionBox->GetComponentRotation()
            : GetActorRotation();

        UNiagaraFunctionLibrary::SpawnSystemAtLocation(
            this,
            HitEffect,
            SpawnLocation,
            SpawnRotation,
            FVector(0.5f, 0.5f, 0.5f),
            true,
            true,
            ENCPoolMethod::None,
            true);
    }

    Super::Destroyed();
}