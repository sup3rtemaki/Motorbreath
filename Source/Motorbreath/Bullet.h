#pragma once

#include "CoreMinimal.h"
#include "DamageActorBase.h"
#include "Bullet.generated.h"

class UStaticMeshComponent;
class UProjectileMovementComponent;
class UNiagaraSystem;
class UPrimitiveComponent;

UCLASS()
class MOTORBREATH_API ABullet : public ADamageActorBase
{
    GENERATED_BODY()

public:
    ABullet();

protected:
    virtual void BeginPlay() override;
    virtual void Destroyed() override;

    UFUNCTION()
    void OnCollisionBoxHit(UPrimitiveComponent* HitComponent, AActor* OtherActor,
        UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

public:
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Bullet")
    TObjectPtr<UStaticMeshComponent> StaticMesh;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Bullet")
    TObjectPtr<UProjectileMovementComponent> ProjectileMovement;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Bullet")
    TObjectPtr<UNiagaraSystem> HitEffect;
};