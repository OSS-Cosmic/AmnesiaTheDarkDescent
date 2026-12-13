#pragma once
#include "BindlessAccess.h"

// Shared raster lighting helpers.
#include "../HostDefinitions.h"
#include "../Constants.h"
import SceneTypes;
import MaterialRaster;
import PerFrame.resource;
import bindless;
import Utils.Color.ColorHelpers;


public static const uint kStandardLightHasGobo = 1u << 0;
public static const uint kStandardLightEnabled = 1u << 1;
public static const uint kStandardBoxBlendReplace = 0u;
public static const uint kStandardBoxBlendAdd = 1u;

public struct StandardBoxLight
{
    public float3 boxMin;
    public uint config;
    public float3 boxMax;
    public uint blendFunc;
    public float3 color;
    public float reserved;
};

// The opaque resolve's constant block. Light counts live in gPerFrame.
public struct StandardLightCounts
{
    public float diffuseColorExposure;
    public float specularIntensity;   // global scale on the resolve's specular
    public uint padding1;
    public uint padding2;
};

public struct StandardLightSurface
{
    public float3 color;       // material color before lighting (AO identity lives here)
    public float3 normal;
    public float3 position;
    public float2 uv;
    public float2 specular;    // legacy spec map: intensity, gloss
    public float specularScale;
};

public float3 standardSafeNormalize(float3 value, float3 fallback)
{
    float squaredLength = dot(value, value);
    return isfinite(squaredLength) && squaredLength > 1.0e-12f
        ? value * rsqrt(squaredLength) : fallback;
}

public bool standardFinite3(float3 value)
{
    return isfinite(value.x) && isfinite(value.y) && isfinite(value.z);
}

public float3 standardOrthoTangent(float3 normal)
{
    float3 axis = abs(normal.z) < 0.999f
        ? float3(0.0f, 0.0f, 1.0f) : float3(0.0f, 1.0f, 0.0f);
    return standardSafeNormalize(cross(axis, normal), float3(1.0f, 0.0f, 0.0f));
}

public float3 standardBoxLight(float3 accumulated, float3 materialColor, float3 position, StandardBoxLight light)
{
    if ((light.config & kStandardLightEnabled) == 0 || !standardFinite3(position)) return accumulated;
    bool inside = position.x >= light.boxMin.x && position.x <= light.boxMax.x &&
                  position.y >= light.boxMin.y && position.y <= light.boxMax.y &&
                  position.z >= light.boxMin.z && position.z <= light.boxMax.z;
    if (!inside) return accumulated;
    // Base game: albedo * colour in display space (deferred_light_box_frag.glsl).
    float3 lightContrib = max(linearToSRGB(max(materialColor, 0.0f)) * light.color, 0.0f);
    return light.blendFunc == 0u ? lightContrib : accumulated + lightContrib;
}

public float3 standardLegacyLight(StandardLightSurface s, float3 V,
                                  float3 lightDir, float3 lightColor,
                                  float attenuation, float visibility,
                                  float lightSpecularScale)
{
    float3 N = standardSafeNormalize(s.normal, float3(0.0f, 0.0f, 1.0f));
    float3 L = standardSafeNormalize(lightDir, float3(0.0f, 0.0f, 1.0f));
    float NoL = max(dot(N, L), 0.0f);
    // Base game evaluates the whole term in display space
    // (deferred_light_frag.glsl): albedo, light colour, gobo, ramps, N.L and
    // shadow are used raw. Re-encode the linear albedo, build that value, then
    // accumulate in display space; the caller decodes the completed sum once.
    float3 diffuse = linearToSRGB(max(s.color, 0.0f)) * lightColor * NoL;

    float3 specular = float3(0.0f);
    if (lightSpecularScale > 0.0f && s.specularScale > 0.0f &&
        s.specular.x > 0.0f)
    {
        float3 viewDirection = standardSafeNormalize(V, N);
        float3 H = standardSafeNormalize(L + viewDirection, N);
        float exponent = exp2(s.specular.y * 10.0f) + 1.0f;
        float value = lightSpecularScale * s.specularScale * s.specular.x *
                      pow(saturate(dot(H, N)), exponent);
        specular = lightColor * value;
    }
    float3 display = (diffuse + specular) * attenuation * visibility;
    return max(display, 0.0f);
}

// All Standard lighting helpers return display-space contributions. Convert
// only after box/point/spot/emission accumulation, at the scene-buffer boundary.
public float3 standardLightingToScene(float3 display)
{
    return sRGBToLinear(saturate(display)) / kSceneExposure;
}

public float3 standardPointGoboDirection(float4x4 lightRotation, float3 worldLightDirection)
{
    return mul((float3x3)lightRotation, worldLightDirection);
}
