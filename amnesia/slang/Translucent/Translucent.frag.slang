#include "BindlessAccess.h"
/// Copyright © 2009-2020 Frictional Games
/// Copyright 2023 Michael Pollind
/// SPDX-License-Identifier: GPL-3.0
//
// Slang port of AmnesiaTheDarkDescent/HPL2/resource/translucency.frag.fsl —
// the non-particle (mesh) translucent path matching MaterialID::Translucent
// in RendererDeferred.cpp:4606-4671.
//
// Scope: diffuse × vertex color × tint, fog, per-blend-mode pre-bias,
// per-object affecting-light level, static cube-map Fresnel reflection with
// rim term, and the UseIlluminationTrans second-draw flow. Hardware blend
// state is selected on the C++ side (one pipeline per blend mode) and the
// shader applies the matching per-pixel color-space transform so the
// output going into the blender is in the right space.
//
// Refraction samples a copy of the preceding scene, matching Standard's
// distance-scaled distortion and optional depth edge check. Reflections are
// added by the separate cube-map draw after composing the copied background.


#include "Constants.h"
import bindless;
import SceneTypes;
import PerFrame.resource;
import Fog;
import Scene;
import Material;             // load*Material / materialAlphaTest / traceShadowRay / traceReflectionHit
// Linear HDR source preparation and gamma-independent opacity.
import BlendModes;
import Utils.Color.ColorHelpers;
import DiffuseShading;

[vk::binding(0, 2)] Texture2D<float4> sceneColorInput;
[vk::binding(1, 2)] Texture2D<float> sceneDepthInput;
[vk::binding(2, 2)] SamplerState sceneColorSampler;
[vk::binding(3, 2)] StructuredBuffer<LightProbeResult> gTranslucentProbeResults;

// Options bitfield mirroring TranslucencyFlags in RendererDeferred.cpp.
// blendMode stays as a separate uint so the existing switch is cheap; this
// field carries the *behaviour* flags the reference packs into the same
// root constant.
#define TRANS_OPT_USE_ILLUMINATION (1u << 0)
#define TRANS_OPT_HAS_TLAS (1u << 1)
#define TRANS_OPT_REFRACTION (1u << 2)

struct TranslucentPushConstants
{
    uint  blendMode;
    float sceneAlpha;
    uint  options;
    uint  lightProbeIndex; // UINT32_MAX when no current-frame measurement exists
};

[vk::push_constant]
TranslucentPushConstants gPushConstants HPL_PUSH_CONSTANT_REGISTER;

struct TranslucentVSOut
{
    [vk::location(0)] float3 viewPos                 : TEXCOORD0;
    [vk::location(1)] float2 uv                      : TEXCOORD1;
    [vk::location(2)] float3 normal                  : TEXCOORD2;
    [vk::location(3)] float3 tangent                 : TEXCOORD3;
    [vk::location(4)] float3 bitangent               : TEXCOORD4;
    [vk::location(5)] float4 color                   : TEXCOORD5;
    [vk::location(6)] nointerpolation uint objectId  : TEXCOORD6;
    float4 posH                    : SV_POSITION;
};

// Schlick-Fresnel — mirrors deferred_common.h.fsl::Fresnel(eDotN, bias, pow).
// The base is clamped to a tiny positive epsilon: eDotN of two normalize()d
// vectors can exceed 1.0 by a ULP at dead-on view angles, and pow() of a
// negative base is NaN (exp2(y·log2(x))) — with MUL blending that poisons the
// framebuffer pixel permanently (saturate doesn't help: FClamp(NaN) is
// undefined in Vulkan). Hit by amnesia_bottle.mat (FrenselPow=0.5).
float computeFresnel(float afEDotN, float afFresnelBias, float afFresnelPow)
{
    float fFacing = max(1.0f - afEDotN, 1.0e-6f);
    return saturate(afFresnelBias + (1.0f - afFresnelBias) * pow(fFacing, afFresnelPow));
}

// Malformed or missing tangent data must not reach lighting or shadow rays.
float3 translucentSafeNormal(float3 value, float3 fallback)
{
    float len2 = dot(value, value);
    return len2 > 1.0e-12f && len2 < 1.0e30f ? value * rsqrt(len2) : fallback;
}

float3 translucentDiffuseLighting(TranslucentVSOut psIn, TranslucentMaterial mat,
                                  float3 posW, float footprintW)
{
    if ((gPushConstants.options & TRANS_OPT_HAS_TLAS) == 0u)
        return float3(0.0f);

    float3 N = translucentSafeNormal(psIn.normal, float3(0, 0, 1));
    if ((mat.materialConfig & kMaterialFlagEnableNormal) != 0u &&
        mat.tex[1] != kInvalidTextureIndex)
    {
        float3 T = translucentSafeNormal(psIn.tangent - N * dot(N, psIn.tangent), float3(0));
        float3 B = translucentSafeNormal(psIn.bitangent - N * dot(N, psIn.bitangent), float3(0));
        if (dot(T, T) > 0.0f && dot(B, B) > 0.0f)
        {
            float3 mapN = sampleBindless2D(mat.tex[1], psIn.uv).xyz * 2.0f - 1.0f;
            N = translucentSafeNormal(mapN.x * T + mapN.y * B + mapN.z * N, N);
        }
    }
    N = translucentSafeNormal(mul(float3x3(gPerFrame.invViewMat), N), float3(0, 1, 0));
    float3 V = translucentSafeNormal(gPerFrame.posW - posW, N);
    // Match kShadeRayEps in the shared direct-lighting walker.
    float3 origin = posW + N * 1.0e-3f;
    CellLights cell = getCellLights(posW);
    float3 irradiance = float3(0.0f);
    for (uint k = 0u; k < cell.count; ++k)
        irradiance += shadeAnalyticLight(posW, N, V, footprintW,
            kDefaultDiffuseRoughness, cellLightAt(cell, k), origin);
    for (uint d = 0u; d < getDirectionalLightCount(); ++d)
        irradiance += shadeAnalyticLight(posW, N, V, footprintW,
            kDefaultDiffuseRoughness, directionalLightId(d), origin);
    return irradiance;
}

// Same blend rules as Standard's refractive translucent pass. The source is
// already prepared for fixed-function blending (including premultiplied alpha).
float3 composeRefraction(uint mode, float4 source, float3 background)
{
    if (mode == kBlendModeAdd) return source.rgb + background;
    if (mode == kBlendModeMul) return source.rgb * background;
    if (mode == kBlendModeMulX2) return 2.0f * source.rgb * background;
    if (mode == kBlendModeAlpha || mode == kBlendModePremulAlpha)
        return source.rgb + background * (1.0f - source.a);
    return background;
}

float2 refractionDirection(TranslucentVSOut v, TranslucentMaterial m)
{
    float3 n = translucentSafeNormal(v.normal, float3(0, 0, 1));
    if ((m.materialConfig & kMaterialFlagEnableNormal) != 0u &&
        m.tex[1] != kInvalidTextureIndex)
    {
        float3 mapN = sampleBindless2D(m.tex[1], v.uv).xyz * 2.0f - 1.0f;
        if ((m.materialConfig & kMaterialFlagUseRefractionNormals) == 0u)
            return mapN.xy;
        float3 t = translucentSafeNormal(v.tangent - n * dot(n, v.tangent), float3(0));
        float3 b = translucentSafeNormal(v.bitangent - n * dot(n, v.bitangent), float3(0));
        n = translucentSafeNormal(mapN.x * t + mapN.y * b + mapN.z * n, n);
    }
    // Hybrid's vertex shader already supplies the tangent frame in view space.
    return n.xy;
}

[shader("fragment")]
float4 psMain(TranslucentVSOut psIn) : SV_TARGET
{
    UniformObject       obj = BINDLESS_SCENE_OBJECTS(psIn.objectId);
    // Entity coverage (prop fade-in / life-length fade-out): fully faded
    // objects draw nothing, matching Standard.translucent.3d.slang.
    if (obj.dissolveAmount <= 0.0f)
        discard;
    TranslucentMaterial mat = loadTranslucentMaterial(obj.materialID);
    bool litDiffuse = (mat.materialConfig & kMaterialFlagLitDiffuse) != 0u &&
        (gPushConstants.blendMode == kBlendModeAlpha || gPushConstants.blendMode == kBlendModePremulAlpha);

    // Reference mask: when the second cube-map-only draw runs, the diffuse /
    // illumination / etc. sample paths are switched off so only the
    // reflection contribution is added on top of the main draw.
    uint textureConfig = mat.materialConfig;
    if ((gPushConstants.options & TRANS_OPT_USE_ILLUMINATION) != 0u)
    {
        textureConfig &= (kMaterialFlagEnableNormal
                        | kMaterialFlagEnableCubeMap
                        | kMaterialFlagEnableCubeMapAlpha);
    }

    float4 diffuseColor = float4(0.0f, 0.0f, 0.0f, 1.0f);
    if ((textureConfig & kMaterialFlagEnableDiffuse) != 0u)
    {
        uint diffuseTex = mat.tex[0];
        if (gPushConstants.blendMode == kBlendModeAdd &&
            (mat.materialConfig & kMaterialFlagSmoothHalo) != 0u)
            diffuseColor = smoothHaloLinearSample(psIn.uv, psIn.color);
        else if (diffuseTex != kInvalidTextureIndex)
            // Legacy grayscale halos are authored RGB color, not linear masks.
            // Keep their hardware sRGB decode: re-encoding here lifts the dim
            // falloff and magnifies BC1 steps before additive HDR composition.
            diffuseColor = translucentLinearSample(
                sampleBindless2D(diffuseTex, psIn.uv), psIn.color,
                gPushConstants.blendMode,
                (mat.materialConfig & kMaterialFlagDiffuseIsMask) != 0u);
    }

    // Partial coverage dissolves through the shared noise map, the same test
    // as Standard.translucent.3d.slang (keep the two in sync).
    uint cfg = mat.materialConfig;
    if (obj.dissolveAmount < 1.0f ||
        (cfg & (kMaterialFlagEnableDissolveAlpha | kMaterialFlagUseDissolveFilter)) != 0u)
    {
        float d = BINDLESS_DISSOLVE_MAP.SampleLevel(BINDLESS_MATERIAL_SAMPLER, psIn.uv, 0).r;
        if ((cfg & kMaterialFlagEnableDissolveAlpha) != 0u)
        {
            d = d * 0.25f + 0.75f;
            float da = 1.0f;
            if (mat.tex[6] != kInvalidTextureIndex)
                da = sampleBindless2DLevel(mat.tex[6], psIn.uv, 0).r;
            d -= 0.25f - da * 0.25f;
        }
        else
            d = d * 0.5f + 0.5f;
        if (d - (1.0f - obj.dissolveAmount * diffuseColor.a) * 0.5f < 0.5f)
            discard;
    }

    // Per-pixel fog (world + per-area). The shared Fog helper returns a
    // visibility scalar — translucents multiply it into the per-pixel alpha
    // so glass/decals fade behind fog without painting the fog colour.
    // Category (a): this world position comes from the view-space position
    // interpolated at the jittered primary raster sample, not from a pixel
    // index; preserving that interpolant keeps the fragment aligned with the
    // sample that produced its material UVs.
    float3 surfacePosW = mul(gPerFrame.invViewMat, float4(psIn.viewPos, 1.0f)).xyz;
    // Derivatives precede divergent per-light/shadow control flow.
    float footprintW = max(length(ddx(surfacePosW)), length(ddy(surfacePosW)));
    if (litDiffuse)
        diffuseColor.rgb *= translucentDiffuseLighting(psIn, mat, surfacePosW, footprintW)
                          * max(mat.litDiffuseScale, 0.0f);
    FogResult fog = computeFog(surfacePosW, gPerFrame.posW);
    float finalAlpha = gPushConstants.sceneAlpha * fog.visibility;

    // One physical measurement per object, shared by the base/reflection draws.
    // Keep the existing per-draw LitDiffuse bypass and material opt-in.
    float lightLevel = 1.0f;
    if (!litDiffuse && (mat.materialConfig & kMaterialFlagAffectedByLightLevel) != 0u)
    {
        if (gPushConstants.lightProbeIndex != 0xffffffffu)
        {
            float3 rgb = gTranslucentProbeResults[gPushConstants.lightProbeIndex].irradiance;
            rgb = float3(isfinite(rgb.x) ? max(rgb.x, 0.0f) : 0.0f,
                         isfinite(rgb.y) ? max(rgb.y, 0.0f) : 0.0f,
                         isfinite(rgb.z) ? max(rgb.z, 0.0f) : 0.0f);
            // Base-game afLightLevel is display-space and max-channel
            // (see lightLevelAt): re-encode the linear probe sum to match.
            lightLevel = saturate(linearToSRGB(max(rgb.x, max(rgb.y, rgb.z))));
        }
        else
        {
            // No TLAS, valid bounds or probe allocation: use the analytic estimate.
            float3 samplePosW = (obj.boundsCenterW.w > 0.5f) ? obj.boundsCenterW.xyz
                                                              : surfacePosW;
            lightLevel = lightLevelAt(samplePosW);
        }
    }

    float4 finalColor = diffuseColor;

    // Refractive base draws defer cube reflection to the additive second draw.
    bool hasCubeMap = (textureConfig & kMaterialFlagEnableCubeMap) != 0u
                      && mat.cubeMapTextureIndex != kInvalidTextureIndex;
    if (hasCubeMap && (gPushConstants.options & TRANS_OPT_REFRACTION) == 0u)
    {
        // Reconstruct view-space surface normal. If a normal map is bound,
        // sample it and rotate into view space via the tangent frame the VS
        // built; otherwise use the interpolated normal directly.
        float3 screenNormal;
        if ((textureConfig & kMaterialFlagEnableNormal) != 0u)
        {
            uint normalTex = mat.tex[1];
            if (normalTex != kInvalidTextureIndex)
            {
                float3 mapNormal = sampleBindless2D(normalTex, psIn.uv).xyz
                                   * 2.0f - 1.0f;
                screenNormal = normalize(mapNormal.x * psIn.tangent
                                       + mapNormal.y * psIn.bitangent
                                       + mapNormal.z * psIn.normal);
            }
            else
            {
                screenNormal = normalize(psIn.normal);
            }
        }
        else
        {
            screenNormal = normalize(psIn.normal);
        }

        // Category (a): the view vector is derived from the interpolated
        // primary-raster view position, not a reconstructed pixel-index ray;
        // no explicit jitter term or unjittered projection belongs here.
        float3 eyeVec   = normalize(psIn.viewPos);
        float  edotN    = max(dot(-eyeVec, screenNormal), 0.0f);
        float  fresnel  = computeFresnel(edotN, mat.frenselBias, mat.frenselPow);

        // reflect() takes the incoming vector — in view space the eye points
        // from camera (origin) toward fragment, which matches eyeVec.
        // Transform back to world via invViewRotationMat to sample the cube
        // (which lives in world space). Matches the reference
        // translucency.frag.fsl cube-map reflection.
        float3 envDirView  = reflect(eyeVec, screenNormal);
        float3 envDirWorld = mul(gPerFrame.invViewRotationMat,
                                 float4(envDirView, 1.0f)).xyz;
        // Cube maps use UNORM views, so decode their color once before
        // adding it to the linear diffuse source.
        float4 reflectionColor =
            BINDLESS_TEXCUBE(NonUniformResourceIndex(mat.cubeMapTextureIndex))
                .Sample(BINDLESS_MATERIAL_SAMPLER, envDirWorld);
        reflectionColor.rgb = sRGBToLinear(reflectionColor.rgb);

        // Optional 2D alpha mask that fades the reflection contribution by UV.
        if ((textureConfig & kMaterialFlagEnableCubeMapAlpha) != 0u)
        {
            uint cubeAlphaTex = mat.tex[7];
            if (cubeAlphaTex != kInvalidTextureIndex)
            {
                float fEnvMapAlpha =
                    sampleBindless2D(cubeAlphaTex, psIn.uv).w;
                reflectionColor *= fEnvMapAlpha;
            }
        }

        // Premultiplied materials require every source contribution to be
        // associated with coverage before ONE / ONE_MINUS_SRC_ALPHA blending.
        if (gPushConstants.blendMode == kBlendModePremulAlpha)
            reflectionColor.rgb *= finalColor.a;

        finalColor.xyz += reflectionColor.xyz
                        * fresnel;

        // Rim reflection term — view-space normal vs -Z. Base clamped positive
        // for the same ULP reason as computeFresnel (abs(dot) can exceed 1).
        if (mat.rimLightMul > 0.0f)
        {
            float fRim = dot(screenNormal, float3(0.0f, 0.0f, -1.0f));
            fRim = pow(max(1.0f - abs(fRim), 1.0e-6f), mat.rimLightPow) * mat.rimLightMul;
            finalColor.xyz += reflectionColor.xyz
                            * fRim;
        }
    }

    // Opacity modulation keeps additive fades and multiplicative neutrals.
    finalColor = applyBlendModulation(gPushConstants.blendMode, finalColor,
                                     finalAlpha, lightLevel);
    if (finalColor.a <= 0.0f)
        discard;
    // The target holds sRGBToLinear(display) / kSceneExposure during this pass
    // (the particle colour-space bracket restores that scale). Unlit authored
    // colour is display-referred, so encode it exactly like Standard; lit
    // radiance is already on the scene scale.
    if (!litDiffuse)
        finalColor = encodeStandardBlendSource(gPushConstants.blendMode, finalColor);
    float4 source = encodeBlendOutputLinear(gPushConstants.blendMode, finalColor);
    if ((gPushConstants.options & TRANS_OPT_REFRACTION) != 0u)
    {
        float2 uv = psIn.posH.xy * gPerFrame.viewTexel;
        float2 dir = refractionDirection(psIn, mat);
        float invDist = min(1.0f / max(-psIn.viewPos.z, 1.0e-3f), 10.0f);
        float2 distorted = uv + float2(dir.x, -dir.y) * mat.refractionScale * invDist;
        if (!all(isfinite(distorted)) || any(distorted < 0.0f) || any(distorted > 1.0f))
            distorted = uv;
        else if ((mat.materialConfig & kMaterialFlagUseRefractionEdgeCheck) != 0u)
        {
            float sceneZ = sceneDepthInput.SampleLevel(sceneColorSampler, distorted, 0);
            if (!isfinite(sceneZ) || sceneZ < psIn.posH.z - 1.0e-3f)
                distorted = uv;
        }
        float3 background = sceneColorInput.SampleLevel(sceneColorSampler, distorted, 0).rgb;
        float3 composed = composeRefraction(gPushConstants.blendMode, source, background);
        if (!all(isfinite(composed))) discard;
        return float4(composed, 1.0f);
    }
    return source;
}
