#include "MedKit.h"

#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

AMedKit::AMedKit()
{
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Mesh(
		TEXT("/Engine/VREditor/BasicMeshes/SM_Cube_01.SM_Cube_01"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Material(
		TEXT("/Engine/VREditor/BasicMeshes/MI_Cube_01.MI_Cube_01"));
	Damage = 25.0;
	ConfigureMesh(Mesh.Object, Material.Object, 2.0);
}
