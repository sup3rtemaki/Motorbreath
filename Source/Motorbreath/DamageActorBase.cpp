#include "DamageActorBase.h"

#include "Bullet.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/DamageType.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInterface.h"
#include "Missile.h"
#include "Net/UnrealNetwork.h"
#include "PhysicsVehicle.h"
#include "TimerManager.h"

static void LogProjectileMeshes(const ADamageActorBase* Actor)
{
    TInlineComponentArray<UStaticMeshComponent*> Meshes;
    Actor->GetComponents(Meshes);
    UE_LOG(LogTemp, Log, TEXT("ProjectileMeshDiagnostics: actor=%s class=%s role=%d predicted=%d age=%.3f actorHidden=%d actorLocation=%s meshes=%d"),
        *Actor->GetName(), *GetNameSafe(Actor->GetClass()), static_cast<int32>(Actor->GetLocalRole()),
        Actor->IsPredictedVisual(), Actor->GetGameTimeSinceCreation(), Actor->IsHidden(), *Actor->GetActorLocation().ToString(), Meshes.Num());
    for (const UStaticMeshComponent* Mesh : Meshes)
    {
        UE_LOG(LogTemp, Log, TEXT("ProjectileMeshDiagnostics Component: actor=%s component=%s mesh=%s material=%s parent=%s registered=%d visible=%d hiddenInGame=%d ownerNoSee=%d onlyOwnerSee=%d mainPass=%d recentlyRendered=%d location=%s scale=%s boundsExtent=%s"),
            *Actor->GetName(), *Mesh->GetName(), *GetNameSafe(Mesh->GetStaticMesh()),
            *GetNameSafe(Mesh->GetMaterial(0)), *GetNameSafe(Mesh->GetAttachParent()),
            Mesh->IsRegistered(), Mesh->IsVisible(), Mesh->bHiddenInGame, Mesh->bOwnerNoSee,
            Mesh->bOnlyOwnerSee, Mesh->bRenderInMainPass, Mesh->WasRecentlyRendered(0.5f),
            *Mesh->GetComponentLocation().ToString(), *Mesh->GetComponentScale().ToString(),
            *Mesh->Bounds.BoxExtent.ToString());
    }
}

ADamageActorBase::ADamageActorBase()
{
    PrimaryActorTick.bCanEverTick = true;

    CollisionBox = CreateDefaultSubobject<UCapsuleComponent>(TEXT("CollisionBox"));
    RootComponent = CollisionBox;

    bReplicates = true;
    SetReplicateMovement(true);
}

void ADamageActorBase::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME_CONDITION(ADamageActorBase, PredictionId, COND_OwnerOnly);
}

void ADamageActorBase::SetPredictionId(int32 InPredictionId)
{
    PredictionId = InPredictionId;
}

void ADamageActorBase::SetPredictedVisual()
{
    bPredictedVisual = true;
    SetReplicates(false);
    SetActorEnableCollision(false);
}

void ADamageActorBase::OnRep_Owner()
{
    Super::OnRep_Owner();
    ReconcilePrediction();
}

void ADamageActorBase::OnRep_PredictionId()
{
    ReconcilePrediction();
}

void ADamageActorBase::Destroyed()
{
    if (HasAuthority() && !bPredictedVisual && PredictionId != 0 && GetWorld() && !GetWorld()->bIsTearingDown)
    {
        if (APhysicsVehicle* Vehicle = Cast<APhysicsVehicle>(GetOwner()))
        {
            Vehicle->CancelPredictedProjectileOnClient(PredictionId);
        }
    }
    Super::Destroyed();
}

void ADamageActorBase::ReconcilePrediction()
{
    if (!HasAuthority() && PredictionId != 0)
    {
        if (APhysicsVehicle* Vehicle = Cast<APhysicsVehicle>(GetOwner()))
        {
            Vehicle->ConfirmPredictedProjectile(PredictionId);
        }
    }
}

void ADamageActorBase::BeginPlay()
{
    Super::BeginPlay();
    ReconcilePrediction();

    // N2: Set Timer (default value 0.0)
    Timer = 0.0;

    const IConsoleVariable* Diagnostics =
        IConsoleManager::Get().FindConsoleVariable(TEXT("motorbreath.BulletDiagnostics"));
    if (Diagnostics && Diagnostics->GetInt() != 0 && (IsA<ABullet>() || IsA<AMissile>()) && GetWorld())
    {
        FTimerDelegate LogMeshes = FTimerDelegate::CreateWeakLambda(this, [this]()
        {
            LogProjectileMeshes(this);
        });
        GetWorldTimerManager().SetTimerForNextTick(LogMeshes);
        FTimerHandle LaterLogHandle;
        GetWorldTimerManager().SetTimer(LaterLogHandle, LogMeshes, 0.2f, false);
    }
}

void ADamageActorBase::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);

    Timer += static_cast<double>(DeltaSeconds);
    if (MaxLifetime > 0.0 && Timer >= MaxLifetime)
    {
        DestroySelf();
    }
}

void ADamageActorBase::CauseDamage(AActor* OtherActor)
{
    if (HasAuthority() && !bPredictedVisual && IsValid(OtherActor) && GetWorld())
    {
        UGameplayStatics::ApplyDamage(
            OtherActor, static_cast<float>(Damage), nullptr, this, UDamageType::StaticClass());
    }
}

void ADamageActorBase::DestroySelf()
{
    Destroy();
}