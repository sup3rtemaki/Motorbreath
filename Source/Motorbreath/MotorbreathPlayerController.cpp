#include "MotorbreathPlayerController.h"

#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputMappingContext.h"
#include "Inventory.h"
#include "PhysicsVehicle.h"
#include "MotorbreathPlayerState.h"
#include "WeaponStruct.h"
#include "Blueprint/UserWidget.h"
#include "Components/ChildActorComponent.h"
#include "Components/InputComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "EngineUtils.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerState.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/StructOnScope.h"
#include "UObject/UnrealType.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "GuidedMissile.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogMotorbreathPlayerController, Log, All);

namespace
{
    FString NormalizeReflectionName(const FString& Name)
    {
        FString Normalized;
        Normalized.Reserve(Name.Len());
        for (const TCHAR Character : Name)
        {
            if (FChar::IsAlnum(Character))
            {
                Normalized.AppendChar(FChar::ToLower(Character));
            }
        }
        return Normalized;
    }

    UFunction* FindBlueprintFunction(UObject* Target, const TCHAR* FunctionName)
    {
        if (!Target)
        {
            return nullptr;
        }

        const FString ExpectedName = NormalizeReflectionName(FunctionName);
        for (TFieldIterator<UFunction> FunctionIt(Target->GetClass(), EFieldIteratorFlags::IncludeSuper);
            FunctionIt; ++FunctionIt)
        {
            if (NormalizeReflectionName(FunctionIt->GetName()) == ExpectedName)
            {
                return *FunctionIt;
            }
        }
        return nullptr;
    }

    FProperty* FindReflectedProperty(UStruct* Struct, const TCHAR* PropertyName)
    {
        if (!Struct)
        {
            return nullptr;
        }

        const FString ExpectedName = NormalizeReflectionName(PropertyName);
        for (TFieldIterator<FProperty> PropertyIt(Struct, EFieldIteratorFlags::IncludeSuper);
            PropertyIt; ++PropertyIt)
        {
            if (NormalizeReflectionName(PropertyIt->GetName()) == ExpectedName)
            {
                return *PropertyIt;
            }
        }
        return nullptr;
    }

    FProperty* FindAuthoredStructField(UStruct* Struct, const TCHAR* FieldName)
    {
        const FString ExpectedName = NormalizeReflectionName(FieldName);
        for (TFieldIterator<FProperty> It(Struct); It; ++It)
        {
            if (NormalizeReflectionName(It->GetAuthoredName()) == ExpectedName)
            {
                return *It;
            }
        }
        return nullptr;
    }

    bool UpdateNativeRadar(APhysicsVehicle* OwnerVehicle, AActor* Radar)
    {
        FArrayProperty* Detected = CastField<FArrayProperty>(
            FindReflectedProperty(Radar->GetClass(), TEXT("DetectedActors")));
        FNumericProperty* RangeProperty = CastField<FNumericProperty>(
            FindReflectedProperty(Radar->GetClass(), TEXT("Range")));
        FStructProperty* Blip = Detected ? CastField<FStructProperty>(Detected->Inner) : nullptr;
        FBoolProperty* Visible = Blip ? CastField<FBoolProperty>(
            FindAuthoredStructField(Blip->Struct, TEXT("Visible"))) : nullptr;
        FStructProperty* Position = Blip ? CastField<FStructProperty>(
            FindAuthoredStructField(Blip->Struct, TEXT("ScreenPosition"))) : nullptr;
        FStructProperty* Color = Blip ? CastField<FStructProperty>(
            FindAuthoredStructField(Blip->Struct, TEXT("Color"))) : nullptr;
        if (!Detected || !RangeProperty || !RangeProperty->IsFloatingPoint() || !Visible ||
            !Position || Position->Struct != TBaseStructure<FVector2D>::Get() ||
            !Color || Color->Struct != TBaseStructure<FLinearColor>::Get())
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Radar %s has incompatible Range or DetectedActors properties."), *GetNameSafe(Radar));
            return false;
        }

        const double Range = RangeProperty->GetFloatingPointPropertyValue(
            RangeProperty->ContainerPtrToValuePtr<void>(Radar));
        if (!FMath::IsFinite(Range) || Range <= 0.0)
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Radar %s has an invalid Range: %g."), *GetNameSafe(Radar), Range);
            return false;
        }

        FScriptArrayHelper Blips(Detected, Detected->ContainerPtrToValuePtr<void>(Radar));
        Blips.EmptyValues();
        const FVector OwnerLocation = OwnerVehicle->GetActorLocation();
        const FRotator OwnerYaw(0.0, OwnerVehicle->GetActorRotation().Yaw, 0.0);
        for (TActorIterator<APhysicsVehicle> It(OwnerVehicle->GetWorld()); It; ++It)
        {
            APhysicsVehicle* Target = *It;
            if (Target == OwnerVehicle)
            {
                continue;
            }
            const FVector Delta = Target->GetActorLocation() - OwnerLocation;
            if (Delta.SizeSquared() > FMath::Square(Range))
            {
                continue;
            }

            const FVector LocalDelta = OwnerYaw.UnrotateVector(Delta);
            const int32 Index = Blips.AddValue();
            uint8* Entry = Blips.GetRawPtr(Index);
            Visible->SetPropertyValue_InContainer(Entry, true);
            *Position->ContainerPtrToValuePtr<FVector2D>(Entry) = FVector2D(
                FMath::Clamp(-LocalDelta.Y / Range, -1.0, 1.0),
                FMath::Clamp(LocalDelta.X / Range, -1.0, 1.0));
            *Color->ContainerPtrToValuePtr<FLinearColor>(Entry) = Target->GetPlayerColor();
        }
        return true;
    }

    FProperty* FindFunctionParameter(UFunction* Function, const TCHAR* ParameterName)
    {
        FProperty* NamedParameter = FindReflectedProperty(Function, ParameterName);
        if (NamedParameter && NamedParameter->HasAnyPropertyFlags(CPF_Parm)
            && !NamedParameter->HasAnyPropertyFlags(CPF_ReturnParm))
        {
            return NamedParameter;
        }
        return nullptr;
    }

    bool InvokeBlueprintFunction(UObject* Target, const TCHAR* FunctionName)
    {
        UFunction* Function = FindBlueprintFunction(Target, FunctionName);
        if (!Function)
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Blueprint function %s was not found on %s."),
                FunctionName, Target ? *Target->GetClass()->GetName() : TEXT("null"));
            return false;
        }

        FStructOnScope Parameters(Function);
        Target->ProcessEvent(Function, Parameters.GetStructMemory());
        return true;
    }

    bool InvokeBlueprintFunctionWithPercent(UObject* Target, const TCHAR* FunctionName, double Percent)
    {
        UFunction* Function = FindBlueprintFunction(Target, FunctionName);
        if (!Function)
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Blueprint function %s was not found on %s."),
                FunctionName, Target ? *Target->GetClass()->GetName() : TEXT("null"));
            return false;
        }

        FProperty* Parameter = FindFunctionParameter(Function, TEXT("NewPercent"));
        FNumericProperty* NumericParameter = CastField<FNumericProperty>(Parameter);
        if (!NumericParameter)
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Blueprint function %s has no numeric NewPercent parameter."), FunctionName);
            return false;
        }

        FStructOnScope Parameters(Function);
        void* ParameterValue = NumericParameter->ContainerPtrToValuePtr<void>(Parameters.GetStructMemory());
        if (NumericParameter->IsFloatingPoint())
        {
            NumericParameter->SetFloatingPointPropertyValue(ParameterValue, Percent);
        }
        else if (NumericParameter->IsInteger())
        {
            NumericParameter->SetIntPropertyValue(ParameterValue, static_cast<int64>(Percent));
        }
        else
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Blueprint function %s has an unsupported NewPercent type."), FunctionName);
            return false;
        }

        Target->ProcessEvent(Function, Parameters.GetStructMemory());
        return true;
    }

    bool CopyWeaponToBlueprintStruct(const FWeaponStruct& Weapon, UScriptStruct* DestinationType,
        void* DestinationStruct)
    {
        const UScriptStruct* SourceStruct = FWeaponStruct::StaticStruct();
        int32 CopiedFieldCount = 0;
        for (TFieldIterator<FProperty> DestinationIt(DestinationType); DestinationIt; ++DestinationIt)
        {
            FProperty* DestinationProperty = *DestinationIt;
            const FString AuthoredName = DestinationProperty->GetAuthoredName();
            FProperty* SourceProperty = FindFProperty<FProperty>(SourceStruct, *AuthoredName);
            if (!SourceProperty || DestinationProperty->ArrayDim != 1 || SourceProperty->ArrayDim != 1)
            {
                UE_LOG(LogMotorbreathPlayerController, Error,
                    TEXT("Cannot find compatible source for weapon field %s in Blueprint struct %s."),
                    *AuthoredName, *DestinationType->GetName());
                return false;
            }

            void* DestinationValue = DestinationProperty->ContainerPtrToValuePtr<void>(DestinationStruct);
            const void* SourceValue = SourceProperty->ContainerPtrToValuePtr<void>(&Weapon);
            const FClassProperty* DestinationClass = CastField<FClassProperty>(DestinationProperty);
            const FClassProperty* SourceClass = CastField<FClassProperty>(SourceProperty);
            if (DestinationClass || SourceClass)
            {
                UClass* Value = SourceClass ? Cast<UClass>(SourceClass->GetObjectPropertyValue(SourceValue)) : nullptr;
                if (!DestinationClass || !SourceClass || (Value && !Value->IsChildOf(DestinationClass->MetaClass)))
                {
                    UE_LOG(LogMotorbreathPlayerController, Error,
                        TEXT("Weapon field %s in Blueprint struct %s cannot hold class %s; it requires a subclass of %s."),
                        *AuthoredName, *DestinationType->GetName(), *GetNameSafe(Value),
                        DestinationClass ? *GetNameSafe(DestinationClass->MetaClass) : TEXT("<not a class property>"));
                    return false;
                }
                DestinationClass->SetObjectPropertyValue(DestinationValue, Value);
            }
            else if (const FObjectPropertyBase* DestinationObject = CastField<FObjectPropertyBase>(DestinationProperty))
            {
                const FObjectPropertyBase* SourceObject = CastField<FObjectPropertyBase>(SourceProperty);
                UObject* Value = SourceObject ? SourceObject->GetObjectPropertyValue(SourceValue) : nullptr;
                if (!SourceObject || (Value && !Value->IsA(DestinationObject->PropertyClass)))
                {
                    UE_LOG(LogMotorbreathPlayerController, Error,
                        TEXT("Weapon field %s in Blueprint struct %s cannot hold object %s."),
                        *AuthoredName, *DestinationType->GetName(), *GetNameSafe(Value));
                    return false;
                }
                DestinationObject->SetObjectPropertyValue(DestinationValue, Value);
            }
            else if (DestinationProperty->SameType(SourceProperty))
            {
                DestinationProperty->CopyCompleteValue(DestinationValue, SourceValue);
            }
            else
            {
                UE_LOG(LogMotorbreathPlayerController, Error,
                    TEXT("Incompatible types for weapon field %s in Blueprint struct %s."),
                    *AuthoredName, *DestinationType->GetName());
                return false;
            }
            ++CopiedFieldCount;
        }

        if (CopiedFieldCount == 0)
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("No compatible fields were found while transferring weapon data to %s."),
                *DestinationType->GetName());
            return false;
        }
        return true;
    }

    bool InvokeBlueprintFunctionWithWeapon(UObject* Target, const TCHAR* FunctionName,
        const FWeaponStruct& Weapon)
    {
        UFunction* Function = FindBlueprintFunction(Target, FunctionName);
        if (!Function)
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Blueprint function %s was not found on %s."),
                FunctionName, Target ? *Target->GetClass()->GetName() : TEXT("null"));
            return false;
        }

        FStructProperty* WeaponParameter = CastField<FStructProperty>(
            FindFunctionParameter(Function, TEXT("NewWeapon")));
        if (!WeaponParameter)
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Blueprint function %s has no struct NewWeapon parameter."), FunctionName);
            return false;
        }

        FStructOnScope Parameters(Function);
        void* DestinationStruct = WeaponParameter->ContainerPtrToValuePtr<void>(Parameters.GetStructMemory());
        if (!CopyWeaponToBlueprintStruct(Weapon, WeaponParameter->Struct, DestinationStruct))
        {
            return false;
        }

        Target->ProcessEvent(Function, Parameters.GetStructMemory());
        return true;
    }

    UObject* GetObjectPropertyValue(UObject* Target, const TCHAR* PropertyName)
    {
        FObjectPropertyBase* Property = CastField<FObjectPropertyBase>(
            FindReflectedProperty(Target ? Target->GetClass() : nullptr, PropertyName));
        return Property ? Property->GetObjectPropertyValue_InContainer(Target) : nullptr;
    }

    bool SetObjectPropertyValue(UObject* Target, const TCHAR* PropertyName, UObject* Value)
    {
        FObjectPropertyBase* Property = CastField<FObjectPropertyBase>(
            FindReflectedProperty(Target ? Target->GetClass() : nullptr, PropertyName));
        if (!Property)
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Object property %s was not found on %s."),
                PropertyName, Target ? *Target->GetClass()->GetName() : TEXT("null"));
            return false;
        }
        if (Value && !Value->IsA(Property->PropertyClass))
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Object %s is incompatible with property %s on %s."),
                *Value->GetClass()->GetName(), PropertyName, *Target->GetClass()->GetName());
            return false;
        }

        Property->SetObjectPropertyValue_InContainer(Target, Value);
        return true;
    }

    bool SetClassPropertyValue(UObject* Target, const TCHAR* PropertyName, UClass* Value)
    {
        FClassProperty* Property = CastField<FClassProperty>(
            FindReflectedProperty(Target ? Target->GetClass() : nullptr, PropertyName));
        if (!Property)
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Class property %s was not found on %s."),
                PropertyName, Target ? *Target->GetClass()->GetName() : TEXT("null"));
            return false;
        }
        if (Value && !Value->IsChildOf(Property->MetaClass))
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Class %s is incompatible with property %s on %s."),
                *Value->GetName(), PropertyName, *Target->GetClass()->GetName());
            return false;
        }

        Property->SetObjectPropertyValue_InContainer(Target, Value);
        return true;
    }

    UClass* GetClassPropertyValue(UObject* Target, const TCHAR* PropertyName)
    {
        FClassProperty* Property = CastField<FClassProperty>(
            FindReflectedProperty(Target ? Target->GetClass() : nullptr, PropertyName));
        return Property ? Cast<UClass>(Property->GetObjectPropertyValue_InContainer(Target)) : nullptr;
    }

    bool InvokeBlueprintFunctionWithObject(UObject* Target, const TCHAR* FunctionName, UObject* Object)
    {
        UFunction* Function = FindBlueprintFunction(Target, FunctionName);
        if (!Function)
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Blueprint function %s was not found on %s."),
                FunctionName, Target ? *Target->GetClass()->GetName() : TEXT("null"));
            return false;
        }

        FProperty* Parameter = nullptr;
        for (TFieldIterator<FProperty> PropertyIt(Function); PropertyIt; ++PropertyIt)
        {
            if (PropertyIt->HasAnyPropertyFlags(CPF_Parm | CPF_OutParm)
                && !PropertyIt->HasAnyPropertyFlags(CPF_ReturnParm))
            {
                Parameter = *PropertyIt;
                break;
            }
        }

        FObjectPropertyBase* ObjectParameter = CastField<FObjectPropertyBase>(Parameter);
        if (!ObjectParameter || (Object && !Object->IsA(ObjectParameter->PropertyClass)))
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Blueprint function %s has no compatible object parameter."), FunctionName);
            return false;
        }

        FStructOnScope Parameters(Function);
        ObjectParameter->SetObjectPropertyValue_InContainer(Parameters.GetStructMemory(), Object);
        Target->ProcessEvent(Function, Parameters.GetStructMemory());
        return true;
    }
}

AMotorbreathPlayerController::AMotorbreathPlayerController()
{
    PrimaryActorTick.bCanEverTick = true;

    static ConstructorHelpers::FObjectFinder<UInputAction> DriveFinder(TEXT("/Game/Input/IA_Drive.IA_Drive"));
    static ConstructorHelpers::FObjectFinder<UInputAction> TurnFinder(TEXT("/Game/Input/IA_Turn.IA_Turn"));
    static ConstructorHelpers::FObjectFinder<UInputAction> FireFinder(TEXT("/Game/Input/IA_Fire.IA_Fire"));
    static ConstructorHelpers::FObjectFinder<UInputAction> HandbrakeFinder(TEXT("/Game/Input/IA_Handbrake.IA_Handbrake"));
    static ConstructorHelpers::FObjectFinder<UInputAction> SelectedWeaponFinder(
        TEXT("/Game/Input/IA_FireSelectedWeapon.IA_FireSelectedWeapon"));
    static ConstructorHelpers::FObjectFinder<UInputAction> CycleAscendingFinder(
        TEXT("/Game/Input/IA_CycleInventoryAsc.IA_CycleInventoryAsc"));
    static ConstructorHelpers::FObjectFinder<UInputAction> CycleDescendingFinder(
        TEXT("/Game/Input/IA_CycleInventoryDesc.IA_CycleInventoryDesc"));
    static ConstructorHelpers::FObjectFinder<UInputMappingContext> CarMappingFinder(
        TEXT("/Game/Input/IMC_Car.IMC_Car"));
    static ConstructorHelpers::FClassFinder<UUserWidget> HUDClassFinder(TEXT("/Game/UI/WB_InGameHUD"));

    if (DriveFinder.Succeeded())
    {
        DriveAction = DriveFinder.Object;
    }
    if (TurnFinder.Succeeded())
    {
        TurnAction = TurnFinder.Object;
    }
    if (FireFinder.Succeeded())
    {
        FireAction = FireFinder.Object;
    }
    if (HandbrakeFinder.Succeeded())
    {
        HandbrakeAction = HandbrakeFinder.Object;
    }
    if (SelectedWeaponFinder.Succeeded())
    {
        FireSelectedWeaponAction = SelectedWeaponFinder.Object;
    }
    if (CycleAscendingFinder.Succeeded())
    {
        CycleInventoryAscendingAction = CycleAscendingFinder.Object;
    }
    if (CycleDescendingFinder.Succeeded())
    {
        CycleInventoryDescendingAction = CycleDescendingFinder.Object;
    }
    if (CarMappingFinder.Succeeded())
    {
        CarMappingContext = CarMappingFinder.Object;
    }
    if (HUDClassFinder.Succeeded())
    {
        InGameHUDClass = HUDClassFinder.Class;
    }
}

void AMotorbreathPlayerController::BeginPlay()
{
    Super::BeginPlay();
    UE_LOG(LogMotorbreathPlayerController, Log, TEXT("Hello"));
    InitializeLocalVehicle(GetPawn());
}

void AMotorbreathPlayerController::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);

    if (!IsValid(PhysicsVehicle) || !IsValid(InGameHUD))
    {
        return;
    }

    InvokeBlueprintFunctionWithPercent(InGameHUD, TEXT("Event Change HealthBar Percent"),
        PhysicsVehicle->GetHealth() / 100.0);
    InvokeBlueprintFunctionWithPercent(InGameHUD, TEXT("Event Change ArmorBar Percent"),
        PhysicsVehicle->GetArmor() / 100.0);
    if (bUpdateRadarInNativeCode && IsValid(RadarManager))
    {
        bUpdateRadarInNativeCode = UpdateNativeRadar(PhysicsVehicle, RadarManager);
    }
}

void AMotorbreathPlayerController::SetupInputComponent()
{
    Super::SetupInputComponent();
    if (!InputComponent)
    {
        UE_LOG(LogMotorbreathPlayerController, Error, TEXT("Input component is unavailable."));
        return;
    }

    InputComponent->BindAction(TEXT("ToggleCamera"), IE_Pressed, this,
        &AMotorbreathPlayerController::HandleToggleCamera);

    UEnhancedInputComponent* EnhancedInput = Cast<UEnhancedInputComponent>(InputComponent);
    if (!EnhancedInput)
    {
        UE_LOG(LogMotorbreathPlayerController, Error,
            TEXT("Player controller input component is not an Enhanced Input component."));
        return;
    }

    if (DriveAction)
    {
        EnhancedInput->BindAction(DriveAction, ETriggerEvent::Triggered, this,
            &AMotorbreathPlayerController::HandleDrive);
        EnhancedInput->BindAction(DriveAction, ETriggerEvent::Completed, this,
            &AMotorbreathPlayerController::HandleDriveCompleted);
    }
    if (TurnAction)
    {
        EnhancedInput->BindAction(TurnAction, ETriggerEvent::Triggered, this,
            &AMotorbreathPlayerController::HandleTurn);
        EnhancedInput->BindAction(TurnAction, ETriggerEvent::Completed, this,
            &AMotorbreathPlayerController::HandleTurnCompleted);
    }
    if (FireAction)
    {
        EnhancedInput->BindAction(FireAction, ETriggerEvent::Triggered, this,
            &AMotorbreathPlayerController::HandleFire);
    }
    if (HandbrakeAction)
    {
        EnhancedInput->BindAction(HandbrakeAction, ETriggerEvent::Triggered, this,
            &AMotorbreathPlayerController::HandleHandbrake);
        EnhancedInput->BindAction(HandbrakeAction, ETriggerEvent::Ongoing, this,
            &AMotorbreathPlayerController::HandleHandbrake);
        EnhancedInput->BindAction(HandbrakeAction, ETriggerEvent::Completed, this,
            &AMotorbreathPlayerController::HandleHandbrakeCompleted);
    }
    if (FireSelectedWeaponAction)
    {
        EnhancedInput->BindAction(FireSelectedWeaponAction, ETriggerEvent::Triggered, this,
            &AMotorbreathPlayerController::HandleFireSelectedWeapon);
    }
    if (CycleInventoryAscendingAction)
    {
        EnhancedInput->BindAction(CycleInventoryAscendingAction, ETriggerEvent::Started, this,
            &AMotorbreathPlayerController::HandleCycleInventoryAscending);
    }
    if (CycleInventoryDescendingAction)
    {
        EnhancedInput->BindAction(CycleInventoryDescendingAction, ETriggerEvent::Started, this,
            &AMotorbreathPlayerController::HandleCycleInventoryDescending);
    }
}

void AMotorbreathPlayerController::OnPossess(APawn* InPawn)
{
    Super::OnPossess(InPawn);
    UE_LOG(LogMotorbreathPlayerController, Log, TEXT("Hello - OnPossess: %s; server=%s; local=%s"),
        *GetNameSafe(InPawn), HasAuthority() ? TEXT("true") : TEXT("false"),
        IsLocalController() ? TEXT("true") : TEXT("false"));

    UE_LOG(LogMotorbreathPlayerController, Log, TEXT("%s"),
        IsLocalController() ? TEXT("IS LOCAL CONTROLLER") : TEXT("NOT LOCAL CONTROLLER"));
    InitializeLocalVehicle(InPawn);
}

void AMotorbreathPlayerController::AcknowledgePossession(APawn* InPawn)
{
    Super::AcknowledgePossession(InPawn);
    if (GetWorld())
    {
        GetWorld()->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this]()
        {
            InitializeLocalVehicle(GetPawn());
        }));
    }
    else
    {
        UE_LOG(LogMotorbreathPlayerController, Error, TEXT("Cannot initialize possession without a world."));
    }
}

void AMotorbreathPlayerController::HandleDrive(const FInputActionValue& Value)
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->SetVehicleAcceleration(Value.Get<float>());
    }
}

void AMotorbreathPlayerController::HandleDriveCompleted(const FInputActionValue&)
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->SetVehicleAcceleration(0.0);
    }
}

void AMotorbreathPlayerController::HandleTurn(const FInputActionValue& Value)
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->SetVehicleSteering(Value.Get<float>(), true);
    }
}

void AMotorbreathPlayerController::HandleTurnCompleted(const FInputActionValue&)
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->SetVehicleSteering(0.0, false);
    }
}

void AMotorbreathPlayerController::HandleFire(const FInputActionValue&)
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->RequestMachineGunFire();
    }
}

void AMotorbreathPlayerController::HandleHandbrake(const FInputActionValue& Value)
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->SetVehicleBrake(Value.Get<float>(), true);
    }
}

void AMotorbreathPlayerController::HandleHandbrakeCompleted(const FInputActionValue&)
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->SetVehicleBrake(0.0, false);
    }
}

void AMotorbreathPlayerController::HandleFireSelectedWeapon(const FInputActionValue&)
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->RequestSelectedWeaponFire();
    }
}

void AMotorbreathPlayerController::HandleCycleInventoryAscending(const FInputActionValue&)
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->CycleInventoryAscending();
    }
}

void AMotorbreathPlayerController::HandleCycleInventoryDescending(const FInputActionValue&)
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->CycleInventoryDescending();
    }
}

void AMotorbreathPlayerController::HandleToggleCamera()
{
    if (APhysicsVehicle* Vehicle = GetControlledVehicle())
    {
        Vehicle->ToggleVehicleCamera();
    }
}

void AMotorbreathPlayerController::HandleWeaponChanged()
{
    if (!IsValid(InGameHUD) || !IsValid(PhysicsVehicleInventory))
    {
        return;
    }

    if (PhysicsVehicleInventory->Weapons.IsEmpty())
    {
        InvokeBlueprintFunction(InGameHUD, TEXT("Event Empty Inventory"));
        return;
    }

    if (!PhysicsVehicleInventory->Weapons.IsValidIndex(PhysicsVehicleInventory->InventoryIndex))
    {
        UE_LOG(LogMotorbreathPlayerController, Error,
            TEXT("Inventory index %d is invalid for %d weapons."),
            PhysicsVehicleInventory->InventoryIndex, PhysicsVehicleInventory->Weapons.Num());
        return;
    }

    InvokeBlueprintFunctionWithWeapon(InGameHUD, TEXT("Event Change Weapon"),
        PhysicsVehicleInventory->Weapons[PhysicsVehicleInventory->InventoryIndex]);
}

void AMotorbreathPlayerController::HandleCurrentWeaponUpdated()
{
    if (IsValid(InGameHUD))
    {
        InvokeBlueprintFunction(InGameHUD, TEXT("Event Update Current Weapon Quantity"));
    }
}

void AMotorbreathPlayerController::InitializeLocalVehicle(APawn* InPawn)
{
    if (!IsLocalController() || !HasActorBegunPlay() || !IsValid(InPawn) || InPawn->GetController() != this ||
        !InPawn->IsA<APhysicsVehicle>() || (PossessedPawn == InPawn && PhysicsVehicle == InPawn))
    {
        return;
    }

    PossessedPawn = InPawn;
    TryConfirmPossession();
}

void AMotorbreathPlayerController::TryConfirmPossession()
{
    if (!IsValid(PossessedPawn))
    {
        if (!GetWorld())
        {
            UE_LOG(LogMotorbreathPlayerController, Error,
                TEXT("Cannot retry possession confirmation without a world."));
            return;
        }
        GetWorld()->GetTimerManager().SetTimer(ConfirmPossessionRetryHandle, this,
            &AMotorbreathPlayerController::TryConfirmPossession, 0.2f, false);
        return;
    }

    GetWorld()->GetTimerManager().ClearTimer(ConfirmPossessionRetryHandle);
    UE_LOG(LogMotorbreathPlayerController, Log,
        TEXT("Initializing local vehicle input for %s."), *GetNameSafe(PossessedPawn));
    SetInputMode(FInputModeGameOnly());
    SetViewTargetWithBlend(PossessedPawn, 0.0f);
    PossessedPawn->EnableInput(this);

    EnsureHUD();
    AddCarMappingContext(true);

    if (IsValid(PhysicsVehicleInventory))
    {
        PhysicsVehicleInventory->WeaponChanged.RemoveDynamic(this,
            &AMotorbreathPlayerController::HandleWeaponChanged);
        PhysicsVehicleInventory->UpdateCurrentWeapon.RemoveDynamic(this,
            &AMotorbreathPlayerController::HandleCurrentWeaponUpdated);
    }

    PhysicsVehicle = Cast<APhysicsVehicle>(PossessedPawn);
    if (!PhysicsVehicle)
    {
        PhysicsVehicleInventory = nullptr;
        UE_LOG(LogMotorbreathPlayerController, Warning,
            TEXT("Possessed pawn %s is not an APhysicsVehicle."), *GetNameSafe(PossessedPawn));
        return;
    }

    PhysicsVehicleInventory = PhysicsVehicle->GetVehicleInventory();
    BindInventoryDelegates();
    UpdateRadarReferences();
}

void AMotorbreathPlayerController::EnsureHUD()
{
    if (IsValid(InGameHUD))
    {
        return;
    }
    if (!InGameHUDClass)
    {
        UE_LOG(LogMotorbreathPlayerController, Error,
            TEXT("In-game HUD class is not configured."));
        return;
    }

    InGameHUD = CreateWidget<UUserWidget>(this, InGameHUDClass);
    if (!InGameHUD)
    {
        UE_LOG(LogMotorbreathPlayerController, Error,
            TEXT("Failed to create in-game HUD widget %s."), *GetNameSafe(InGameHUDClass.Get()));
        return;
    }
    InGameHUD->AddToViewport();
}

void AMotorbreathPlayerController::AddCarMappingContext(bool bClearExistingMappings)
{
    ULocalPlayer* LocalPlayer = GetLocalPlayer();
    UEnhancedInputLocalPlayerSubsystem* InputSubsystem = LocalPlayer
        ? LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>()
        : nullptr;
    if (!InputSubsystem)
    {
        UE_LOG(LogMotorbreathPlayerController, Error,
            TEXT("Enhanced Input local-player subsystem is unavailable."));
        return;
    }
    if (!CarMappingContext)
    {
        UE_LOG(LogMotorbreathPlayerController, Error, TEXT("Car input mapping context is not configured."));
        return;
    }

    if (bClearExistingMappings)
    {
        InputSubsystem->ClearAllMappings();
    }
    InputSubsystem->AddMappingContext(CarMappingContext, 0);
}

void AMotorbreathPlayerController::BindInventoryDelegates()
{
    if (!IsValid(PhysicsVehicleInventory))
    {
        UE_LOG(LogMotorbreathPlayerController, Warning,
            TEXT("The possessed vehicle has no inventory component."));
        return;
    }

    PhysicsVehicleInventory->WeaponChanged.AddUniqueDynamic(this,
        &AMotorbreathPlayerController::HandleWeaponChanged);
    PhysicsVehicleInventory->UpdateCurrentWeapon.AddUniqueDynamic(this,
        &AMotorbreathPlayerController::HandleCurrentWeaponUpdated);
    HandleWeaponChanged();
    if (!PhysicsVehicleInventory->Weapons.IsEmpty())
    {
        HandleCurrentWeaponUpdated();
    }
}

void AMotorbreathPlayerController::UpdateRadarReferences()
{
    if (IsValid(RadarManager))
    {
        RemoveTickPrerequisiteActor(RadarManager);
    }
    bUpdateRadarInNativeCode = false;
    RadarManager = nullptr;

    if (!IsValid(PhysicsVehicle) || !IsValid(InGameHUD))
    {
        return;
    }

    UChildActorComponent* RadarComponent = Cast<UChildActorComponent>(
        GetObjectPropertyValue(PhysicsVehicle, TEXT("RadarManagerComponent")));
    AActor* RadarActor = RadarComponent ? RadarComponent->GetChildActor() : nullptr;
    if (!RadarActor)
    {
        UE_LOG(LogMotorbreathPlayerController, Warning,
            TEXT("The vehicle radar child actor is unavailable."));
        return;
    }
    UObject* RadarWidget = GetObjectPropertyValue(InGameHUD, TEXT("UW_Radar"));
    if (!RadarWidget)
    {
        UE_LOG(LogMotorbreathPlayerController, Error,
            TEXT("HUD property UW_Radar is missing or unset."));
        return;
    }

    if (!SetObjectPropertyValue(RadarWidget, TEXT("RadarManager"), RadarActor))
    {
        return;
    }

    RadarManager = RadarActor;
    // Let the Blueprint's tick finish before replacing its legacy vehicle list.
    AddTickPrerequisiteActor(RadarManager);
    bUpdateRadarInNativeCode = UpdateNativeRadar(PhysicsVehicle, RadarManager);
}

APhysicsVehicle* AMotorbreathPlayerController::GetControlledVehicle() const
{
    if (IsValid(PhysicsVehicle) && PhysicsVehicle == GetPawn())
    {
        return PhysicsVehicle;
    }
    return nullptr;
}

void AMotorbreathPlayerController::Client_NotifyReady_Implementation()
{
    UGameInstance* GameInstance = GetGameInstance();
    UClass* SelectedClass = GetClassPropertyValue(GameInstance, TEXT("SelectedVehicleClass"));
    if (!SelectedClass)
    {
        UE_LOG(LogMotorbreathPlayerController, Error,
            TEXT("SelectedVehicleClass is missing or unset on the game instance."));
        return;
    }

    Server_SetSelectedVehicleClass(SelectedClass);
}

void AMotorbreathPlayerController::Server_SetSelectedVehicleClass_Implementation(
    TSubclassOf<APawn> VehicleClass)
{
    APlayerState* CurrentPlayerState = PlayerState;
    if (!CurrentPlayerState)
    {
        UE_LOG(LogMotorbreathPlayerController, Error,
            TEXT("Cannot set the selected vehicle class without a player state."));
        return;
    }
    if (AMotorbreathPlayerState* NativePlayerState = Cast<AMotorbreathPlayerState>(CurrentPlayerState))
    {
        if (!NativePlayerState->SetSelectedVehicleClass(VehicleClass))
        {
            return;
        }
    }
    else
    {
        if (!SetClassPropertyValue(CurrentPlayerState, TEXT("SelectedVehicleClass"), VehicleClass.Get()))
        {
            return;
        }
        CurrentPlayerState->ForceNetUpdate();
    }

    AGameModeBase* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode() : nullptr;
    if (!GameMode)
    {
        UE_LOG(LogMotorbreathPlayerController, Error,
            TEXT("Vehicle_GameMode is unavailable on the server."));
        return;
    }
    InvokeBlueprintFunctionWithObject(GameMode, TEXT("Server_RequestSpawnVehicle"), this);
}

void AMotorbreathPlayerController::Client_ConfirmPossession_Implementation(APawn* InPawn)
{
    if (InPawn && PossessedPawn == InPawn && PhysicsVehicle == InPawn)
    {
        return;
    }
    PossessedPawn = InPawn;
    TryConfirmPossession();
}

void AMotorbreathPlayerController::Client_CreateHUDAndMappingContext_Implementation()
{
    InGameHUD = nullptr;
    EnsureHUD();
    AddCarMappingContext(false);
    UpdateRadarReferences();
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNativeRadarTest, "Motorbreath.Radar.VehicleDetection",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FNativeRadarTest::RunTest(const FString& Parameters)
{
    UClass* RadarClass = LoadClass<AActor>(nullptr,
        TEXT("/Game/Blueprints/HUD/BP_RadarManager.BP_RadarManager_C"));
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Radar Blueprint class"), RadarClass) ||
        !TestNotNull(TEXT("Test world"), World))
    {
        if (World)
        {
            World->DestroyWorld(false);
        }
        return false;
    }

    FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
    Context.SetCurrentWorld(World);
    AActor* Radar = World->SpawnActor<AActor>(RadarClass);
    APhysicsVehicle* Owner = World->SpawnActor<APhysicsVehicle>();
    APhysicsVehicle* Target = World->SpawnActor<APhysicsVehicle>();
    FNumericProperty* Range = Radar ? CastField<FNumericProperty>(
        FindReflectedProperty(Radar->GetClass(), TEXT("Range"))) : nullptr;
    FArrayProperty* Detected = Radar ? CastField<FArrayProperty>(
        FindReflectedProperty(Radar->GetClass(), TEXT("DetectedActors"))) : nullptr;
    FStructProperty* Blip = Detected ? CastField<FStructProperty>(Detected->Inner) : nullptr;
    FStructProperty* Position = Blip ? CastField<FStructProperty>(
        FindAuthoredStructField(Blip->Struct, TEXT("ScreenPosition"))) : nullptr;
    FBoolProperty* Visible = Blip ? CastField<FBoolProperty>(
        FindAuthoredStructField(Blip->Struct, TEXT("Visible"))) : nullptr;
    if (!TestNotNull(TEXT("Radar actor"), Radar) || !TestNotNull(TEXT("Owner vehicle"), Owner) ||
        !TestNotNull(TEXT("Target vehicle"), Target) || !TestNotNull(TEXT("Range property"), Range) ||
        !TestTrue(TEXT("Range is floating point"), Range && Range->IsFloatingPoint()) ||
        !TestNotNull(TEXT("DetectedActors property"), Detected) ||
        !TestNotNull(TEXT("Blip position property"), Position) ||
        !TestNotNull(TEXT("Blip visible property"), Visible) ||
        !TestTrue(TEXT("Blip position is a vector2D"),
            Position && Position->Struct == TBaseStructure<FVector2D>::Get()))
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
        return false;
    }

    Range->SetFloatingPointPropertyValue(Range->ContainerPtrToValuePtr<void>(Radar), 1000.0);
    Target->SetActorLocation(FVector(500.0, 0.0, 0.0));
    TestTrue(TEXT("Initial update succeeds"), UpdateNativeRadar(Owner, Radar));
    FScriptArrayHelper Blips(Detected, Detected->ContainerPtrToValuePtr<void>(Radar));
    TestEqual(TEXT("Only the other vehicle is shown"), Blips.Num(), 1);
    if (Blips.Num() == 1)
    {
        const FVector2D Result = *Position->ContainerPtrToValuePtr<FVector2D>(Blips.GetRawPtr(0));
        TestTrue(TEXT("Forward vehicle is above center"), Result.Equals(FVector2D(0.0, 0.5)));
        TestTrue(TEXT("Detected vehicle is visible"),
            Visible->GetPropertyValue_InContainer(Blips.GetRawPtr(0)));
    }

    Target->SetActorLocation(FVector(0.0, 500.0, 0.0));
    TestTrue(TEXT("Side update succeeds"), UpdateNativeRadar(Owner, Radar));
    if (Blips.Num() == 1)
    {
        const FVector2D Result = *Position->ContainerPtrToValuePtr<FVector2D>(Blips.GetRawPtr(0));
        TestTrue(TEXT("Right-hand vehicle has the correct horizontal coordinate"),
            Result.Equals(FVector2D(-0.5, 0.0)));
    }
    else
    {
        AddError(TEXT("Side update should contain one vehicle."));
    }

    Target->SetActorLocation(FVector(1001.0, 0.0, 0.0));
    APhysicsVehicle* LateTarget = World->SpawnActor<APhysicsVehicle>();
    if (TestNotNull(TEXT("Late vehicle"), LateTarget))
    {
        LateTarget->SetActorLocation(FVector(0.0, 1000.0, 0.0));
        Owner->SetActorRotation(FRotator(0.0, 90.0, 0.0));
        TestTrue(TEXT("Second update succeeds"), UpdateNativeRadar(Owner, Radar));
        TestEqual(TEXT("Out-of-range vehicle is excluded and late vehicle at boundary is included"),
            Blips.Num(), 1);
        if (Blips.Num() == 1)
        {
            const FVector2D Result = *Position->ContainerPtrToValuePtr<FVector2D>(Blips.GetRawPtr(0));
            TestTrue(TEXT("Radar rotates with the owner's yaw"), Result.Equals(FVector2D(0.0, 1.0)));
        }
    }

    GEngine->DestroyWorldContext(World);
    World->DestroyWorld(false);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWeaponHUDConversionTest, "Motorbreath.Inventory.WeaponHUDConversion",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWeaponHUDConversionTest::RunTest(const FString& Parameters)
{
    UScriptStruct* BlueprintStruct = LoadObject<UScriptStruct>(
        nullptr, TEXT("/Game/Blueprints/Inventory/S_WeaponStruct.S_WeaponStruct"));
    if (!TestNotNull(TEXT("Blueprint weapon struct"), BlueprintStruct))
    {
        return false;
    }

    auto FindField = [BlueprintStruct](const TCHAR* Name) -> FProperty*
    {
        for (TFieldIterator<FProperty> It(BlueprintStruct); It; ++It)
        {
            if (It->GetAuthoredName() == Name)
            {
                return *It;
            }
        }
        return nullptr;
    };

    FIntProperty* Id = CastField<FIntProperty>(FindField(TEXT("Id")));
    FStrProperty* Name = CastField<FStrProperty>(FindField(TEXT("Name")));
    FIntProperty* Quantity = CastField<FIntProperty>(FindField(TEXT("Quantity")));
    FClassProperty* WeaponClass = CastField<FClassProperty>(FindField(TEXT("Weapon")));
    FObjectPropertyBase* Thumbnail = CastField<FObjectPropertyBase>(FindField(TEXT("Thumbnail")));
    FObjectPropertyBase* Mesh = CastField<FObjectPropertyBase>(FindField(TEXT("Mesh")));
    if (!TestNotNull(TEXT("Id field"), Id) || !TestNotNull(TEXT("Name field"), Name) ||
        !TestNotNull(TEXT("Quantity field"), Quantity) || !TestNotNull(TEXT("Weapon field"), WeaponClass) ||
        !TestNotNull(TEXT("Thumbnail field"), Thumbnail) || !TestNotNull(TEXT("Mesh field"), Mesh) ||
        !TestTrue(TEXT("Weapon field accepts an actor class"), WeaponClass->MetaClass->IsChildOf(AActor::StaticClass())))
    {
        return false;
    }

    FWeaponStruct Weapon;
    Weapon.Id = 7;
    Weapon.Name = TEXT("Homing");
    Weapon.Quantity = 10;
    Weapon.Weapon = WeaponClass->MetaClass;
    Weapon.Thumbnail = NewObject<UTexture2D>();
    Weapon.Mesh = NewObject<UStaticMesh>();
    FStructOnScope Destination(BlueprintStruct);
    void* Data = Destination.GetStructMemory();
    if (!TestTrue(TEXT("Weapon data converts to the Blueprint struct"),
        CopyWeaponToBlueprintStruct(Weapon, BlueprintStruct, Data)))
    {
        return false;
    }

    TestEqual(TEXT("Weapon ID"), Id->GetPropertyValue_InContainer(Data), Weapon.Id);
    TestEqual(TEXT("Weapon name"), Name->GetPropertyValue_InContainer(Data), Weapon.Name);
    TestEqual(TEXT("Weapon quantity"), Quantity->GetPropertyValue_InContainer(Data), Weapon.Quantity);
    TestTrue(TEXT("Weapon class"), WeaponClass->GetObjectPropertyValue_InContainer(Data) == Weapon.Weapon.Get());
    TestTrue(TEXT("Weapon thumbnail"), Thumbnail->GetObjectPropertyValue_InContainer(Data) == Weapon.Thumbnail.Get());
    TestTrue(TEXT("Weapon mesh"), Mesh->GetObjectPropertyValue_InContainer(Data) == Weapon.Mesh.Get());

    if (!AGuidedMissile::StaticClass()->IsChildOf(WeaponClass->MetaClass))
    {
        Weapon.Weapon = AGuidedMissile::StaticClass();
        AddExpectedError(TEXT("cannot hold class"), EAutomationExpectedErrorFlags::Contains, 1);
        TestFalse(TEXT("Incompatible weapon classes are rejected"),
            CopyWeaponToBlueprintStruct(Weapon, BlueprintStruct, Data));
    }
    return true;
}
#endif
