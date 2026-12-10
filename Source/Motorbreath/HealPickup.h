#pragma once

#include "CoreMinimal.h"
#include "DamageActorBase.h"
#include "HealPickup.generated.h"

class UMaterialInterface;
class UNiagaraSystem;
class UStaticMesh;
class UPrimitiveComponent;
class UStaticMeshComponent;

/** Shared behaviour of the med kit and repair kit. The server applies the heal; every machine plays the effect. */
UCLASS(Abstract)
class MOTORBREATH_API AHealPickup : public ADamageActorBase
{
    GENERATED_BODY()

public:
    AHealPickup();

    virtual void Tick(float DeltaSeconds) override;

    UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Heal Pickup")
    TObjectPtr<UStaticMeshComponent> StaticMesh;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Heal Pickup")
    bool bReady = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Heal Pickup")
    double MaxSpawnTimeWait = 2.0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Heal Pickup")
    TObjectPtr<UNiagaraSystem> PickupEffect;

protected:
    virtual void BeginPlay() override;

    UFUNCTION()
    void OnCollisionBoxBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor,
        UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep,
        const FHitResult& SweepResult);

    UFUNCTION(NetMulticast, Reliable)
    void Multicast_PlayPickupEffect();

    /** Sets the mesh asset, material and the transform shared by both kits. */
    void ConfigureMesh(UStaticMesh* Mesh, UMaterialInterface* Material, double Scale);

private:
    bool bCollected = false;
};
