#include "RepairKit.h"

#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

ARepairKit::ARepairKit()
{
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Mesh(
		TEXT("/Engine/VREditor/BasicMeshes/SM_Cube_02.SM_Cube_02"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Material(
		TEXT("/Engine/VREditor/BasicMeshes/MI_Cube_02.MI_Cube_02"));
	Damage = 25.0;
	ConfigureMesh(Mesh.Object, Material.Object, 1.0);
}
