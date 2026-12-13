#pragma once

// Source-level accessors for the engine-global bindless set 0 (bindless.slang).
//
// Vulkan / DXIL declare set 0 as discrete globals (gTextures2D[], gSceneObjects,
// ...). Metal has no unbounded descriptor arrays and ignores register spaces,
// so under -DMETAL bindless.slang instead declares one argument buffer,
// `gBindless` (ParameterBlock<BindlessSet0>), holding the same resources as
// fixed-size members. Shader code goes through these macros so one source
// compiles for every target; the non-Metal expansions are textually identical
// to the old direct accesses, keeping SPIR-V/DXIL output unchanged.
//
// Preprocessor macros do not cross Slang `import` boundaries: every file that
// uses one must `#include "BindlessAccess.h"` itself (and `import bindless;`
// for the declarations the macros name).

#ifdef __SLANG_COMPILER__
#if defined(METAL)
    #define BINDLESS_TEX2D(i)               gBindless.textures2D[i]
    #define BINDLESS_TEXCUBE(i)             gBindless.texturesCube[i]
    #define BINDLESS_TEX2DARRAY(i)          gBindless.textures2DArray[i]
    #define BINDLESS_ANIM_TEX(i)            gBindless.animTex[i]
    #define BINDLESS_MATERIAL_SAMPLER       gBindless.materialSampler
    #define BINDLESS_SCENE_OBJECTS(i)       gBindless.sceneObjects[i]
    #define BINDLESS_MATERIALS(i)           gBindless.materials[i]
    #define BINDLESS_SLOT_GENERATION(i)     gBindless.bindlessSlotGeneration[i]
    #define BINDLESS_LIGHT_GRID_COUNT(i)    gBindless.lightGridCount[i]
    #define BINDLESS_LIGHT_GRID_LIST(i)     gBindless.lightGridList[i]
    #define BINDLESS_LIGHT_GRID_WEIGHT(i)   gBindless.lightGridWeight[i]
    #define BINDLESS_DISSOLVE_MAP           gBindless.dissolveMap
#else
    #define BINDLESS_TEX2D(i)               gTextures2D[i]
    #define BINDLESS_TEXCUBE(i)             gTexturesCube[i]
    #define BINDLESS_TEX2DARRAY(i)          gTextures2DArray[i]
    #define BINDLESS_ANIM_TEX(i)            gAnimTex[i]
    #define BINDLESS_MATERIAL_SAMPLER       gMaterialSampler
    #define BINDLESS_SCENE_OBJECTS(i)       gSceneObjects[i]
    #define BINDLESS_MATERIALS(i)           gMaterials[i]
    #define BINDLESS_SLOT_GENERATION(i)     gBindlessSlotGeneration[i]
    #define BINDLESS_LIGHT_GRID_COUNT(i)    gLightGridCount[i]
    #define BINDLESS_LIGHT_GRID_LIST(i)     gLightGridList[i]
    #define BINDLESS_LIGHT_GRID_WEIGHT(i)   gLightGridWeight[i]
    #define BINDLESS_DISSOLVE_MAP           gDissolveMap
#endif
#endif
