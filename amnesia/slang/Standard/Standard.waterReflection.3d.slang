#include "BindlessAccess.h"
// Bounded planar water capture. This is an ordinary raster pass; it never
// invokes the main renderer and therefore cannot recurse through water.
#include "Constants.h"
import Utils.Color.ColorHelpers;   // sRGBToLinear / linearToSRGB
import PerFrame.resource;
import SceneTypes;
import MaterialRaster;
import StandardLighting;
import bindless;
import ILight;
import Brdf;
import RC.RcSample;

// Lights are the world's light buffers (kWorldSet), unshadowed: the capture is
// a low-detail reflection, not a second opaque resolve.

struct ReflectionPush { float4 plane; };
[vk::push_constant] ReflectionPush gPushConstants HPL_PUSH_CONSTANT_REGISTER;
struct I { float3 p:POSITION; float3 n:NORMAL; float4 t:TANGENT; float4 c:COLOR; float2 uv:TEXCOORD0; };
struct V { float3 p:POSITION; float3 n:NORMAL; float2 uv:TEXCOORD0; nointerpolation uint id:OBJECTID; float4 h:SV_POSITION; };
struct ReflectionOutputs { float4 color:SV_TARGET0; float4 position:SV_TARGET1; };

[shader("vertex")]
V vsMain(I x, uint di:SV_InstanceID, uint bi:SV_StartInstanceLocation)
{
    V v; v.id=di+bi; UniformObject o=BINDLESS_SCENE_OBJECTS(v.id);
    v.p=mul(o.modelMat,float4(x.p,1)).xyz;
    v.n=standardSafeNormalize(mul(transpose((float3x3)o.invModelMat),x.n),float3(0,1,0));
    v.uv=mul(o.uvMat,float4(x.uv,0,1)).xy;
    v.h=mul(gPerFrame.projMat,mul(gPerFrame.viewMat,float4(v.p,1)));
    return v;
}

[shader("fragment")]
ReflectionOutputs psMain(V v)
{
    if (dot(gPushConstants.plane.xyz,v.p)+gPushConstants.plane.w < 0.0f) discard;
    UniformObject o=BINDLESS_SCENE_OBJECTS(v.id);
    // Same coverage gate as every other Standard raster pass. Without it,
    // alpha-cutout geometry -- grates, slime nets, foliage -- reflects as
    // solid quads. No parallax here, so the raw UV is the lookup.
    VertexData vd = {}; vd.posW = v.p; vd.normalW = v.n; vd.texC = v.uv;
    if (materialAlphaTest(vd, o.materialID, o.dissolveAmount)) discard;
    DiffuseMaterial m=loadDiffuseMaterial(o.materialID);
    float3 c=float3(0.18f,0.22f,0.28f);
    if (m.tex[0]!=kInvalidTextureIndex) c=sampleBindless2D(m.tex[0],v.uv).rgb;
    float3 n=standardSafeNormalize(v.n,float3(0,1,0));
    float3 V=standardSafeNormalize(gPerFrame.posW-v.p,n);
    float3 irradiance=float3(0,0,0);
    LightSample ls;
    for(uint i=0u;i<gPerFrame.pointLightCount;i++) {
        PointLight l=gPointLights[i];
        if(l.radius>0.0f&&l.sample(v.p,0.0f,ls))
            irradiance+=ls.Li*max(dot(n,ls.dir),0.0f)*evalDiffuseDemodulated(n,V,ls.dir,kDefaultDiffuseRoughness);
    }
    for(uint i=0u;i<gPerFrame.spotLightCount;i++) {
        SpotLight l=gSpotLights[i];
        if(l.radius>0.0f&&l.sample(v.p,0.0f,ls))
            irradiance+=ls.Li*max(dot(n,ls.dir),0.0f)*evalDiffuseDemodulated(n,V,ls.dir,kDefaultDiffuseRoughness);
    }
    for(uint i=0u;i<gPerFrame.areaLightCount;i++) {
        RectLight l=gAreaLights[i];
        if(l.radius>0.0f&&l.sample(v.p,0.0f,ls))
            irradiance+=ls.Li*max(dot(n,ls.dir),0.0f)*evalDiffuseDemodulated(n,V,ls.dir,kDefaultDiffuseRoughness);
    }
    for(uint i=0u;i<gPerFrame.directionalLightCount;i++) {
        DirectionalLight l=gDirectionalLights[i];
        if(l.radius>0.0f&&l.sample(v.p,0.0f,ls))
            irradiance+=ls.Li*max(dot(n,ls.dir),0.0f)*evalDiffuseDemodulated(n,V,ls.dir,kDefaultDiffuseRoughness);
    }
    irradiance+=rcIndirect(v.p,n);
    float3 lit=max(c,0.0f)*irradiance;
    // Unlit geometry keeps the retail sky-tint fallback, encoded to scene units.
    if (all(irradiance==float3(0,0,0)))
        lit=sRGBToLinear(saturate(linearToSRGB(max(c,0.0f))*gPerFrame.skyBoxColor.rgb))/kSceneExposure;
    // Emission as the opaque resolve adds it.
    if (m.tex[5]!=kInvalidTextureIndex&&isfinite(o.illuminationAmount)&&o.illuminationAmount>0.0f)
        lit+=max(sampleBindless2D(m.tex[5],v.uv).rgb,0.0f)*o.illuminationAmount;
    ReflectionOutputs output;
    output.color = float4(lit,1.0f);
    output.position = float4(v.p,1.0f);
    return output;
}
