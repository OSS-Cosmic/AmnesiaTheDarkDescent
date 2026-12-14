#pragma once
#include "BindlessAccess.h"
// Shared direct lighting with optional RC visibility and indirect diffuse.
#include "RtDiffuseColor.h"
import PerFrame.resource;
import StandardLighting;
import SceneTypes;
import MaterialRaster;
import bindless;
import ILight;
import Brdf;
import Utils.Color.ColorHelpers; // linearToSRGB / sRGBToLinear for the decal fold

[vk::binding(0,2)] Texture2D<float4> standardColorInput;
[vk::binding(1,2)] Texture2D<float4> standardPositionInput;
[vk::binding(2,2)] Texture2D<float4> standardNormalInput;
[vk::binding(3,2)] Texture2D<float4> standardShadingNormalInput;
[vk::binding(4,2)] Texture2D<uint4>  standardSurfaceInput;
[vk::binding(7,2)] ConstantBuffer<StandardLightCounts> standardLightCounts;
#if defined(STANDARD_RC)
import RC.RcCommon;
import RC.RcSample;
[vk::binding(58,2)] Texture2DArray<float4> gRcVisibility;
#endif
[vk::binding(12,2)] Texture2D<float> standardAmbientOcclusionInput;
// Type="Decal" mesh accumulators: multiply (cleared white), add (cleared black).
[vk::binding(14,2)] Texture2D<float4> standardDecalMulInput;
[vk::binding(15,2)] Texture2D<float4> standardDecalAddInput;

struct LightAccum
{
    float3 diffuse;
    float3 specular;
};

// `specularScale`: the light's legacy specular amount (authored diffuse
// alpha). Fill lights authored with 0 must not add highlights.
void accumulateLight(inout LightAccum acc, SurfaceBRDF s, float3 V,
                     LightSample ls, float visibility, float specularScale)
{
    float NoL = dot(s.N, ls.dir);
    if (NoL <= 0.0f || visibility <= 0.0f) return;
    float3 LiNoL = ls.Li * (NoL * visibility);
    acc.diffuse += LiNoL * evalDiffuseDemodulated(s.N, V, ls.dir, kDefaultDiffuseRoughness);
    if (s.hasSpecular && specularScale > 0.0f)
        // Legacy light highlights had no Fresnel term: constant F0, GGX shape.
        acc.specular += LiNoL * (evalSpecularNoFresnel(s, V, ls.dir) * specularScale);
}

struct V { float4 posH : SV_POSITION; float2 uv : TEXCOORD0; };

V standardLightVertex(uint id)
{
    V v;
    v.uv = float2(float((id << 1) & 2), float(id & 2));
    v.posH = float4(v.uv * 2.0f - 1.0f, 0.0f, 1.0f);
    return v;
}

float4 standardLightPixel(V v)
{
    uint2 pixel = uint2(v.posH.xy);
    float4 color = standardColorInput.Load(int3(pixel, 0));
    float4 position = standardPositionInput.Load(int3(pixel, 0));
    float4 normal = standardNormalInput.Load(int3(pixel, 0));
    uint4 packed = standardSurfaceInput.Load(int3(pixel, 0));
    if (position.w <= 0.0f) return float4(0.0f, 0.0f, 0.0f, 0.0f);

    uint materialID = packed.y;
    float2 uv = asfloat(packed.zw);
    DiffuseMaterial material = loadDiffuseMaterial(materialID);
    float2 specular = float2(0.0f);
    bool readsSpecular = material.tex[3] != kInvalidTextureIndex &&
        (material.materialConfig & kMaterialFlagEnableSpecular) != 0u;
    UniformObject object = BINDLESS_SCENE_OBJECTS(packed.x);
    bool readsEmission = material.tex[5] != kInvalidTextureIndex &&
        isfinite(object.illuminationAmount) && object.illuminationAmount > 0.0f;
    // Every material texture read in this fullscreen pass takes the surface's
    // own UV footprint, written by the G-buffer pass into the .w of the two
    // normal targets (|dUV/dx|, |dUV/dy|; reconstruct from the triangle,
    // fallback from hardware derivatives). Implicit derivatives would
    // differentiate across a silhouette, and a neighbour-pixel guess fails on
    // thin parts; both pick the coarsest mip and paint the texture's average
    // along the edge. Axis-aligned: the mip is exact, only the anisotropy
    // direction is approximated.
    float2 uvDx = float2(0.0f), uvDy = float2(0.0f);
    if (readsSpecular || readsEmission)
    {
        float footprintX = normal.w;
        float footprintY = standardShadingNormalInput.Load(int3(pixel, 0)).w;
        uvDx = float2(isfinite(footprintX) ? max(footprintX, 0.0f) : 0.0f, 0.0f);
        uvDy = float2(0.0f, isfinite(footprintY) ? max(footprintY, 0.0f) : 0.0f);
    }
    if (readsSpecular)
        specular = sampleBindless2DGrad(material.tex[3], uv, uvDx, uvDy).xy;

    StandardLightSurface surface;
    // Base game order on its gamma G-buffer colour: Type="Decal" meshes blend
    // in, then SSAO multiplies it (eDeferredSSAO_OnColorBuffer), then lights
    // read it. Do both in display space. Untouched pixels skip the round trip
    // so plain surfaces keep exact albedo.
    float3 decalMul = standardDecalMulInput.Load(int3(pixel, 0)).rgb;
    float3 decalAdd = standardDecalAddInput.Load(int3(pixel, 0)).rgb;
    // Clamp so the 1x1 "unoccluded" fallback reads its only texel.
    uint aoWidth, aoHeight;
    standardAmbientOcclusionInput.GetDimensions(aoWidth, aoHeight);
    uint2 aoPixel = min(pixel, uint2(max(aoWidth, 1u) - 1u, max(aoHeight, 1u) - 1u));
    float surfaceAo = standardAmbientOcclusionInput.Load(int3(aoPixel, 0)).x;
#if defined(STANDARD_RC)
    // RC traces exact direct shadows and occludes indirect at cascade scale, so
    // AO only attenuates the indirect terms below; folding it into albedo would
    // darken lit surfaces and double the cascades' large-scale occlusion.
    const float albedoAo = 1.0f;
#else
    // No-RC fallback has no indirect term: keep the base game's albedo multiply.
    const float albedoAo = surfaceAo;
#endif
    float3 albedo = color.rgb;
    bool decalTouched = any(decalMul != float3(1.0f)) || any(decalAdd != float3(0.0f));
    if (decalTouched || albedoAo != 1.0f)
    {
        float3 albedoDisplay = linearToSRGB(max(albedo, 0.0f));
        if (decalTouched)
            albedoDisplay = saturate(albedoDisplay * decalMul + decalAdd);
        albedo = sRGBToLinear(albedoDisplay * albedoAo);
    }
    surface.color = albedo; // pre-light material color, decals (and fallback AO) applied
    surface.position = position.xyz;
    surface.uv = uv;
    surface.specular = specular;
    surface.specularScale =
        ((material.materialConfig & kMaterialFlagEnableSpecular) != 0u &&
         material.tex[3] != kInvalidTextureIndex) ? 1.0f : 0.0f;
    surface.normal = mul((float3x3)gPerFrame.invViewRotationMat,
                         standardShadingNormalInput.Load(int3(pixel, 0)).xyz);

    // Hoisted: the light loops below are divergent, where derivatives are
    // undefined. The footprint drives projected-gobo LOD, as in ILight.
    float3 positionDx = ddx(surface.position);
    float3 positionDy = ddy(surface.position);
    float footprint = max(length(positionDx), length(positionDy));
    if (!isfinite(footprint)) footprint = 0.0f;

    float3 V = standardSafeNormalize(gPerFrame.posW - surface.position,
                                     surface.normal);
    // Specular-only BRDF: the diffuse lobe is accumulated demodulated.
    SurfaceBRDF brdf;
    brdf.N = standardSafeNormalize(surface.normal, float3(0.0f, 1.0f, 0.0f));
    brdf.albedo = float3(0.0f);
    brdf.hasSpecular = surface.specularScale > 0.0f;
    brdf.rough = clamp(glossToGGXAlpha(surface.specular.y), kMinRough, 1.0f);
    brdf.F0 = float3(0.04f * saturate(surface.specular.x));
    brdf.fresnelPow = max(material.frenselPow, 1.0f);

    // The counts are slot capacities: holes and lights this renderer must not
    // draw carry radius 0.
    LightAccum acc;
    acc.diffuse = float3(0.0f);
    acc.specular = float3(0.0f);
    LightAccum shadowed;
    shadowed.diffuse = float3(0.0f);
    shadowed.specular = float3(0.0f);
#if defined(STANDARD_RC)
    bool traceShadows = true;
#else
    bool traceShadows = false;
#endif
    bool allCast = gPerFrame.allLightsCastShadows != 0u;
    LightSample ls;
    for (uint i = 0u; i < gPerFrame.pointLightCount; ++i)
    {
        PointLight light = gPointLights[i];
        if (light.radius <= 0.0f || !light.sample(surface.position, footprint, ls))
            continue;
        if (dot(brdf.N, ls.dir) <= 0.0f) continue;
        if (traceShadows && (allCast || light.castsShadow())) accumulateLight(shadowed, brdf, V, ls, 1.0f, light.getSpecularScale());
        else accumulateLight(acc, brdf, V, ls, 1.0f, light.getSpecularScale());
    }
    for (uint i = 0u; i < gPerFrame.spotLightCount; ++i)
    {
        SpotLight light = gSpotLights[i];
        if (light.radius <= 0.0f || !light.sample(surface.position, footprint, ls))
            continue;
        if (dot(brdf.N, ls.dir) <= 0.0f) continue;
        if (traceShadows && (allCast || light.castsShadow())) accumulateLight(shadowed, brdf, V, ls, 1.0f, light.getSpecularScale());
        else accumulateLight(acc, brdf, V, ls, 1.0f, light.getSpecularScale());
    }
    for (uint i = 0u; i < gPerFrame.areaLightCount; ++i)
    {
        RectLight light = gAreaLights[i];
        if (light.radius <= 0.0f || !light.sample(surface.position, footprint, ls))
            continue;
        if (dot(brdf.N, ls.dir) <= 0.0f) continue;
        if (traceShadows && (allCast || light.castsShadow())) accumulateLight(shadowed, brdf, V, ls, 1.0f, light.getSpecularScale());
        else accumulateLight(acc, brdf, V, ls, 1.0f, light.getSpecularScale());
    }
    for (uint i = 0u; i < gPerFrame.directionalLightCount; ++i)
    {
        DirectionalLight light = gDirectionalLights[i];
        if (light.radius <= 0.0f || !light.sample(surface.position, footprint, ls))
            continue;
        if (traceShadows && (allCast || light.castsShadow())) accumulateLight(shadowed, brdf, V, ls, 1.0f, light.getSpecularScale());
        else accumulateLight(acc, brdf, V, ls, 1.0f, light.getSpecularScale());
    }

#if defined(STANDARD_RC)
    // Screen-space AO supplies contact occlusion below the cascade cell size.
    float3 indirect = rcIndirect(surface.position,brdf.N) * surfaceAo;
    // Diffuse and specular visibility are separate ratios: an occluded light's
    // highlight must not survive on other lights' diffuse visibility.
    float3 visibility = float3(1), specularVisibility = float3(1);
    if (traceShadows)
    {
        visibility = saturate(gRcVisibility.Load(int4(pixel,0,0)).rgb);
        specularVisibility = saturate(gRcVisibility.Load(int4(pixel,2,0)).rgb);
    }
    // Indirect specular from the cascades along the reflection vector. Cubemap
    // materials already fold their reflection into the G-buffer colour.
    float3 indirectSpecular = float3(0);
    if (brdf.hasSpecular && (material.materialConfig & kMaterialFlagEnableCubeMap) == 0u)
    {
        float noV = saturate(dot(brdf.N, V));
        float2 sb = rcEnvBrdfScaleBias(noV, brdf.rough);
        float3 env = saturate(brdf.F0 * sb.x + sb.y);
        // Specular occlusion from AO (Lagarde & de Rousiers 2014).
        float specularAo = saturate(pow(noV + surfaceAo, exp2(-16.0f * sqrt(brdf.rough) - 1.0f)) - 1.0f + surfaceAo);
        indirectSpecular = rcSpecular(surface.position, reflect(-V, brdf.N), brdf.rough) * env * specularAo;
    }
    if (gRc.shadowDebug == 7u)
        return float4(float3(gRcVisibility.Load(int4(pixel, 1, 0)).a), 1.0f);
    if (gRc.shadowDebug == 8u) return float4(indirect, 1.0f);
    if (gRc.shadowDebug == 9u) return float4(shadowed.specular * specularVisibility + acc.specular, 1.0f);
    if (gRc.shadowDebug == 10u) return float4(indirectSpecular, 1.0f);
    if (gRc.shadowDebug == 11u) return float4(rcConfidenceView(surface.position, brdf.N), 1.0f);
    if (gRc.shadowDebug != 0u) return float4(visibility, 1.0f);
    acc.specular += shadowed.specular * specularVisibility;
    acc.diffuse += shadowed.diffuse * visibility;

    acc.diffuse += indirect;
    acc.specular += indirectSpecular;
#endif // STANDARD_RC

    acc.specular *= max(standardLightCounts.specularIntensity, 0.0f);

    // Same combine as the ray-traced composite: albedo once over the
    // demodulated diffuse with the presentation colour correction, specular on
    // top, then emission.
    float3 result = rtDiffuseColor(surface.color, acc.diffuse,
                                   standardLightCounts.diffuseColorExposure)
                  + acc.specular;

    // Emission as the ray-traced composite adds it: illumination texel times the
    // object's glow, linear.
    if (readsEmission)
        result += max(sampleBindless2DGrad(material.tex[5], uv, uvDx, uvDy).rgb, 0.0f) *
                  object.illuminationAmount;

    // Scene radiance, the same quantity the ray-traced composite writes.
    return float4(result, 1.0f);
}
