#if WITH_DEV_AUTOMATION_TESTS

#include "../Mine.h"

#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMinePlacementTest, "Motorbreath.Damage.MinePlacement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMinePlacementTest::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World))
    {
        return false;
    }

    FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
    Context.SetCurrentWorld(World);
    World->InitializeActorsForPlay(FURL());
    World->BeginPlay();

    AActor* Ground = World->SpawnActor<AActor>();
    if (!TestNotNull(TEXT("Ground actor"), Ground))
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
        return false;
    }
    UBoxComponent* GroundBox = NewObject<UBoxComponent>(Ground);
    Ground->SetRootComponent(GroundBox);
    GroundBox->SetBoxExtent(FVector(500.0, 500.0, 10.0));
    GroundBox->SetCollisionProfileName(TEXT("BlockAll"));
    GroundBox->RegisterComponent();
    GroundBox->SetWorldLocation(FVector(0.0, 0.0, -10.0));

    AMine* Mine = World->SpawnActor<AMine>(
        AMine::StaticClass(), FVector(0.0, 0.0, 250.0), FRotator::ZeroRotator);
    UCapsuleComponent* Capsule = Mine ? Cast<UCapsuleComponent>(Mine->GetRootComponent()) : nullptr;
    if (TestNotNull(TEXT("Mine"), Mine) &&
        TestNotNull(TEXT("Mine capsule"), Capsule) &&
        TestNotNull(TEXT("Mine mesh"), Mine->StaticMesh.Get()))
    {
        TestEqual(TEXT("Mine uses the original mesh"),
            GetNameSafe(Mine->StaticMesh->GetStaticMesh()), FString(TEXT("ControlRig_Hexagon_solid")));
        TestTrue(TEXT("Mine capsule rests above the ground"),
            FMath::IsNearlyEqual(Mine->GetActorLocation().Z, Capsule->GetScaledCapsuleHalfHeight(), 0.1));
        TestTrue(TEXT("Mine mesh sits on the ground"),
            FMath::IsNearlyEqual(Mine->StaticMesh->GetComponentLocation().Z, 0.0, 0.1));
        static_cast<AActor*>(Mine)->Tick(0.1f);
        TestTrue(TEXT("Armed mine has query and physics collision"),
            Capsule->GetCollisionEnabled() == ECollisionEnabled::QueryAndPhysics);
        TestTrue(TEXT("Armed mine blocks vehicles"),
            Capsule->GetCollisionResponseToChannel(ECC_Vehicle) == ECR_Block);
        TestTrue(TEXT("Armed mine generates physics hit events"),
            Capsule->BodyInstance.bNotifyRigidBodyCollision);
    }

    const FVector AirborneLocation(2000.0, 0.0, 250.0);
    AddExpectedError(TEXT("ground trace missed"), EAutomationExpectedErrorFlags::Contains, 1);
    AMine* AirborneMine = World->SpawnActor<AMine>(
        AMine::StaticClass(), AirborneLocation, FRotator::ZeroRotator);
    if (TestNotNull(TEXT("Mine without ground"), AirborneMine))
    {
        TestTrue(TEXT("A missed ground trace preserves the spawn location"),
            AirborneMine->GetActorLocation().Equals(AirborneLocation, 0.1));
    }

    GEngine->DestroyWorldContext(World);
    World->DestroyWorld(false);
    return true;
}

#endif
