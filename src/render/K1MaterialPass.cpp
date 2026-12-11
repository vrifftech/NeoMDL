#include "render/K1MaterialPass.hpp"
#include "core/SceneQueries.hpp"
#include "render/DesktopMaterialPrograms.hpp"
#include "render/K1MaterialPrograms.hpp"
#include "render/SkinMaterialPrograms.hpp"
#include "render/ShaderMeshRenderer.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cmath>
#include <neoshared/glu/ByteMipmaps.hpp>

namespace neomdl::render {
namespace {
namespace g=gl;
using namespace desktop_programs;
using Path=material::TriMeshRenderPath;
Path selectedPath(const MeshDrawParameters& p) {
    if(!p.engineCpuSkin) {
        // Odyssey's bump helpers delegate before enabling a vertex program
        // when GetBumpMapLights is empty.
        if(p.material.engineGame==material::EngineMaterialGame::Kotor1 && p.skinBumpLights.empty()) {
            switch(p.material.renderPath) {
            case Path::BumpMapped:
            case Path::NormalMapped:return Path::Flat;
            case Path::LightMappedBumpDiffuse:
            case Path::LightMappedBumpSpecular:return Path::LightMapped;
            default:break;
            }
        }
        return p.material.renderPath;
    }
    if(p.material.skinEnvironmentAvailable)return Path::EnvironmentMapped;
    return p.skinOwnerAlpha>=1.0f && p.material.vertexOpacity>=1.0f &&
        p.material.engineSkinBumpTangent&&(!p.material.engineHardware.nv1xLevelShaders||p.material.engineAtiValidation)
        ?Path::BumpmapFallback:Path::Flat;
}
Path unwrappedPath(Path path) {
    switch(path) {
    case Path::FlatVP:return Path::Flat;
    case Path::LightmappedVP:return Path::LightMapped;
    case Path::EnvironmentMappedVP:return Path::EnvironmentMapped;
    case Path::EMLMVP:return Path::EMLM;
    default:return path;
    }
}
std::string_view ordinaryVertexProgram(Path path) {
    switch(path) {
    case Path::FlatVP:
    case Path::LightmappedVP:return k1_programs::Standard;
    case Path::EnvironmentMappedVP:return k1_programs::standardEnvironmentVertex(false);
    case Path::EMLMVP:return k1_programs::standardEnvironmentVertex(true);
    default:return {};
    }
}
#define K1_FIXED_GL(X) \
 X(g::Boolean,IsTexture,(g::UInt)) \
 X(void,DeleteTextures,(g::Size,const g::UInt*)) \
 X(void,PushClientAttrib,(g::UInt)) X(void,PopClientAttrib,()) \
 X(void,EnableClientState,(g::Enum)) X(void,DisableClientState,(g::Enum)) \
 X(void,ClientActiveTexture,(g::Enum)) \
 X(void,VertexPointer,(g::Int,g::Enum,g::Size,const void*)) \
 X(void,NormalPointer,(g::Enum,g::Size,const void*)) \
 X(void,ColorPointer,(g::Int,g::Enum,g::Size,const void*)) \
 X(void,TexCoordPointer,(g::Int,g::Enum,g::Size,const void*)) \
 X(void,TexGeni,(g::Enum,g::Enum,g::Int)) \
 X(void,Lightfv,(g::Enum,g::Enum,const float*)) \
 X(void,Lightf,(g::Enum,g::Enum,float)) \
 X(void,LoadIdentity,()) X(void,MultMatrixf,(const float*)) \
 X(void,Color4fv,(const float*)) X(void,MultiTexCoord4fv,(g::Enum,const float*))
struct FixedApi {
#define DECLARE(ret,name,args) using name##Fn=ret (NEOMDL_GL_CALL*)args;name##Fn name{};
 K1_FIXED_GL(DECLARE)
#undef DECLARE
 bool load(const g::Loader& loader,std::string& error) {
#define LOAD(ret,name,args) name=reinterpret_cast<name##Fn>(loader("gl" #name));if(!name){error="Engine K1 material requires gl" #name;return false;}
 K1_FIXED_GL(LOAD)
#undef LOAD
 return true;
 }
};
#undef K1_FIXED_GL
void enabled(g::Api& a,g::Enum cap,bool value){if(value)a.Enable(cap);else a.Disable(cap);}
// GLRender::InitializeATIFragmentShaders 0x2e2294 and 0x2e334d. Unlike
// K2's ordinary VP path, fixed texgen and matrices produce these coordinates.
const char* lightmapFragment=R"ARB(!!ARBfp1.0
TEMP base, lm, primary;
TEX base, fragment.texcoord[0], texture[0], 2D;
TEX lm, fragment.texcoord[1], texture[1], 2D;
ADD primary.rgb, fragment.color.primary, lm;
MUL base.a, fragment.color.primary.a, base.a;
MUL base.rgb, base, primary;
MOV result.color, base;
END
)ARB";
std::string buildEnvironmentFragment(bool cube,bool lightmap,bool nvidia=false) {
    if(!lightmap) {
        // K1's non-fog environment FP has the same LRP as K2's fog variant.
        std::string text=cube?skin_programs::CubeEnvironmentFogFragment:skin_programs::EnvironmentFogFragment;
        const std::string fog="LRP r0.rgb, v1.r, c[1], r0;\n";
        text.erase(text.find(fog),fog.size());return text;
    }
    return std::string("!!ARBfp1.0\nTEMP base,lm,env,rgb,term;\n")+
        "TEX base, fragment.texcoord[0], texture[0], 2D;\n"
        "TEX lm, fragment.texcoord[1], texture[1], 2D;\n"
        "TEX env, fragment.texcoord[2], texture[2], "+(cube?"CUBE":"2D")+";\n"
        "MUL rgb.rgb, fragment.color.primary, base;\n"
        +(nvidia?"MAD_SAT rgb.rgb, lm, base, rgb;\n":"MAD rgb.rgb, lm, base, rgb;\n")+
        "SUB term.a, 1.0, base.a;\n"
        "MUL term.rgb, env, term.a;\n"
        +(nvidia?"ADD_SAT rgb.rgb, rgb, term;\n":"ADD rgb.rgb, rgb, term;\n")+
        "MOV rgb.a, program.local[0].a;\nMOV result.color, rgb;\nEND\n";
}
std::string buildNv1xFragment(bool environment,bool cube) {
    // EnableCombiners command26 0x30d189, command21 0x30ca16.
    // General-combiner sum outputs saturate before the next stage.
    std::string text="!!ARBfp1.0\n";
    text+="TEMP base,other,value;\nTEX base,fragment.texcoord[0],texture[0],2D;\n";
    text+="TEX other,fragment.texcoord[1],texture[1],";text+=environment&&cube?"CUBE;\n":"2D;\n";
    if(environment)text+="SUB value.a,1.0,base.a;\nMUL_SAT value.rgb,other,value.a;\nMOV value.a,1.0;\n";
    else text+="ADD_SAT value.rgb,fragment.color.primary,other;\nMUL_SAT value.rgb,base,value;\nMUL value.a,fragment.color.primary.a,base.a;\n";
    text+="MOV result.color,value;\nEND\n";return text;
}
enum class FixedFragment {
    Lightmap,Bump,Environment,CubeEnvironment,LightmapEnvironment,LightmapCubeEnvironment,
    NvLightmap,NvEnvironment,NvCubeEnvironment,NvLightmapEnvironment,NvLightmapCubeEnvironment
};
std::array<std::string,4> fogFragments(const std::string& source) {
    return {{source,fogFragment(source,model::FogMode::Linear),
        fogFragment(source,model::FogMode::Exponential),
        fogFragment(source,model::FogMode::ExponentialSquared)}};
}
const std::string& fixedFogFragment(FixedFragment fragment,model::FogMode fog) {
    static const std::array<std::array<std::string,4>,11> sources{{
        fogFragments(lightmapFragment),fogFragments(skin_programs::BumpFragment),
        fogFragments(buildEnvironmentFragment(false,false)),fogFragments(buildEnvironmentFragment(true,false)),
        fogFragments(buildEnvironmentFragment(false,true)),fogFragments(buildEnvironmentFragment(true,true)),
        fogFragments(buildNv1xFragment(false,false)),fogFragments(buildNv1xFragment(true,false)),
        fogFragments(buildNv1xFragment(true,true)),
        fogFragments(buildEnvironmentFragment(false,true,true)),fogFragments(buildEnvironmentFragment(true,true,true))
    }};
    const auto mode=fog==model::FogMode::Disabled?0u:fog==model::FogMode::Exponential?2u:
        fog==model::FogMode::ExponentialSquared?3u:1u;
    return sources[static_cast<std::size_t>(fragment)][mode];
}
const std::string& environmentFragment(const MeshDrawParameters& p,bool lightmap) {
    if(!p.material.engineHardware.atiFragmentShaders) {
        if(!lightmap)return fogFragment(environmentFragmentSource(p.environmentCube,EnvironmentBlend::RegisterCombiners),p.fog.mode);
        return fixedFogFragment(p.environmentCube?FixedFragment::NvLightmapCubeEnvironment:FixedFragment::NvLightmapEnvironment,p.fog.mode);
    }
    const bool cube=p.environmentCube;
    return fixedFogFragment(lightmap?(cube?FixedFragment::LightmapCubeEnvironment:FixedFragment::LightmapEnvironment):
        (cube?FixedFragment::CubeEnvironment:FixedFragment::Environment),p.fog.mode);
}
const std::string& nv1xFragment(const MeshDrawParameters& p,bool environment) {
    return fixedFogFragment(environment?(p.environmentCube?FixedFragment::NvCubeEnvironment:FixedFragment::NvEnvironment):
        FixedFragment::NvLightmap,p.fog.mode);
}
const std::string& selectedLightmapFragment(const MeshDrawParameters& p,model::FogMode fog) {
    // Command26 is dispatched to different ATI and NVIDIA programs.
    return fixedFogFragment(p.material.engineGame==material::EngineMaterialGame::Kotor2 ||
        p.material.engineHardware.atiFragmentShaders?FixedFragment::Lightmap:FixedFragment::NvLightmap,fog);
}
const char* shinyFragment(const MeshDrawParameters& p) {
    return p.material.engineHardware.atiFragmentShaders?skin_programs::ShinyFragment:k1_programs::ShinyFragmentNV;
}
const std::string& litStandard(ProgramCache& programs,const MeshDrawParameters& p,const char* body=k1_programs::Standard) {
    return programs.lightProgram(body,p.lights.data(),std::min(p.lightCount,p.lights.size()));
}
std::vector<PreviewLight> bumpBaseLights(const MeshDrawParameters& p) {
    std::vector<PreviewLight> lights;
    for(std::size_t n=0;n<std::min(p.lightCount,p.lights.size());++n)
        if(p.material.renderPath==Path::LightMappedBumpSpecular ||
           std::none_of(p.skinBumpLights.begin(),p.skinBumpLights.end(),
               [&](const auto& bump){return bump.id==p.lights[n].id;}))lights.push_back(p.lights[n]);
    return lights;
}
const std::string bumpVertex=std::string(k1_programs::Bump)+"END\n";
const std::string& k1BumpFragment(const MeshDrawParameters& p) {
    return fogFragment(k1_programs::bumpFragment(p.material.engineHardware.atiFragmentShaders,
        selectedPath(p)==Path::NormalMapped),p.fog.mode);
}
const std::string& lightmapBumpVertex(bool specular) {
    static const std::array<std::string,2> sources=[] {
        std::array<std::string,2> result{{k1_programs::Bump,k1_programs::Bump}};
        // cBumpMapSpecularVP normalizes R0 before DST. Its attenuation uses
        // distance, while cBumpMapDiffuseVP retains squared distance there.
        const std::string normalize="MUL   vReg10, vReg10, vLength.w;\n";
        result[1].erase(result[1].find(normalize),normalize.size());
        result[1].insert(result[1].find("DST vTemp"),normalize);
        for(auto& source:result)source+="MOV result.texcoord[4], vertex.attrib[9];\n";
        return result;
    }();
    return sources[specular?1:0];
}
const std::string& lightmapBumpFragment(bool specular) {
    static const std::array<std::string,2> sources=[] {
        std::array<std::string,2> result;
        for(unsigned specular=0;specular<2;++specular) {
            result[specular]="!!ARBfp1.0\nTEMP normal, direction, amount, base, lightmap, value;\n"
                "PARAM lightColor = program.local["+std::to_string(specular?0:1)+"];\n"
                "TEX normal, fragment.texcoord[0], texture[0], 2D;\n"
                "TEX direction, fragment.texcoord["+std::to_string(specular?2:1)+"], texture[1], CUBE;\n"
                "TEX lightmap, fragment.texcoord[4], texture[2], 2D;\n"
                "TEX base, fragment.texcoord[3], texture[3], 2D;\n"
                "MAD normal.xyz, normal, 2.0, -1.0;\nMAD direction.xyz, direction, 2.0, -1.0;\n"
                "DP3_SAT amount.x, normal, direction;\n"
                "MOV_SAT value.rgb, lightColor;\n"
                "MUL_SAT value.rgb, fragment.color.secondary, value;\n";
            if(specular)result[specular]+=
                "MUL lightmap.rgb, lightmap, base;\n"
                "MAD_SAT lightmap.rgb, fragment.color.primary, base, lightmap;\n"
                "MAD_SAT result.color.rgb, amount.x, value, lightmap;\n";
            else result[specular]+=
                "MAD_SAT value.rgb, amount.x, value, fragment.color.primary;\n"
                "ADD_SAT value.rgb, value, lightmap;\n"
                "MUL result.color.rgb, value, base;\n";
            result[specular]+="MOV result.color.a, 1.0;\nEND\n";
        }
        return result;
    }();
    // Both K1 lightmapped bump helpers disable fog until after their draws.
    return sources[specular?1:0];
}
}
std::vector<EngineRigidVertex> engineRigidVertices(const model::Mesh& mesh,const model::DeformedMesh* pose) {
    std::vector<EngineRigidVertex> result;result.reserve(mesh.vertices.size());
    for(std::size_t n=0;n<mesh.vertices.size();++n) {
        const auto& source=mesh.vertices[n];EngineRigidVertex v;
        v.position=pose&&pose->valid?pose->positions[n]:source.position;
        v.normal=pose&&pose->valid?(pose->rawSkinNormals.empty()?model::deformedNormalAt(mesh,*pose,n):pose->rawSkinNormals[n]):mesh.normalAt(n);
        for(unsigned c=0;c<4;++c)v.color[c]=source.color[c]/255.0f;
        v.uv0=source.texcoord0;v.uv1=source.texcoord1;
        v.basis4=source.tangentBasis.bitangent;v.basis5=source.tangentBasis.tangent;v.basis6=source.tangentBasis.normal;
        if(mesh.mdxTangentOffset==0xffffffffu) {
            v.basis4={1,0,0};v.basis5={0,1,0};v.basis6={0,0,1};
        }
        result.push_back(v);
    }
    return result;
}
struct K1MaterialPass::Impl : ProgramCache {
    FixedApi fixed; g::UInt lookup{};
    void makeLookup(g::Api& a,EngineMaterialState& state) {
        // K1 MakeLookUpTexture 0x30bb7a, invoked by command29 before its
        // six Bind calls. Preserve allocation/binding lifetime even though
        // this ATI material never samples the lookup texture.
        if(fixed.IsTexture(lookup))return;
        neoshared::glu::ByteImage source{256,256,2,{}};source.bytes.resize(256*256*2);
        for(unsigned y=0;y<256;++y){const auto alpha=static_cast<std::uint8_t>(std::pow(static_cast<double>(y)/255.0,5.0)*255.99);for(unsigned x=0;x<256;++x){float lum=static_cast<float>(x)/255.0f;lum=lum*255.99000549316406f;source.bytes[(y*256+x)*2]=static_cast<std::uint8_t>(lum);source.bytes[(y*256+x)*2+1]=alpha;}}
        a.GenTextures(1,&lookup);a.ActiveTexture(g::Texture0);a.BindTexture(g::Texture2D,lookup);state.bind(0,false,lookup);
        g::Int maximum{};a.GetIntegerv(0x0d33,&maximum);
        const auto levels=neoshared::glu::buildByteMipmaps(source,static_cast<unsigned>(maximum));
        for(std::size_t n=0;n<levels.size();++n){const auto& level=levels[n];a.TexImage2D(g::Texture2D,static_cast<g::Int>(n),0x190a,level.width,level.height,0,0x190a,0x1401,level.bytes.data());}
        a.TexParameteri(g::Texture2D,0x2802,0x812f);a.TexParameteri(g::Texture2D,0x2803,0x812f);a.TexParameteri(g::Texture2D,0x2800,0x2601);a.TexParameteri(g::Texture2D,0x2801,0x2703);
    }
};
K1MaterialPass::K1MaterialPass():impl_(std::make_unique<Impl>()){}
K1MaterialPass::~K1MaterialPass()=default;
void K1MaterialPass::setLoader(const g::Loader& loader){impl_->loader=loader;}
bool K1MaterialPass::prepare(g::Api& a,const MeshDrawParameters& p,std::string& error) {
    auto& i=*impl_;
    if(!i.ready){if(!i.loader||!i.x.load(i.loader,error)||!i.fixed.load(i.loader,error))return false;
    i.ready=true;}
    const auto path=selectedPath(p);
    const auto vertex=ordinaryVertexProgram(path);
    if(!vertex.empty() && !i.program(a,VP,i.lightProgram(vertex,p.lights.data(),
        std::min(p.lightCount,p.lights.size())),error))return false;
    switch(unwrappedPath(path)) {
    case Path::LightMapped: return i.program(a,FP,selectedLightmapFragment(p,p.fog.mode),error)!=0;
    case Path::EnvironmentMapped:
        return !p.material.engineHardware.nv1xLevelShaders ||
            i.program(a,FP,environmentFragment(p,false),error)!=0;
    case Path::EMLM:return i.program(a,FP,environmentFragment(p,true),error)!=0;
    case Path::EMBM:
        return i.program(a,VP,litStandard(i,p),error)&&
            i.program(a,VP,k1_programs::shinyVertex(p.material.engineHardware.atiFragmentShaders),error)&&
            i.program(a,FP,shinyFragment(p),error);
    case Path::LightMappedBumpSpecular:
    case Path::LightMappedBumpDiffuse:
    case Path::BumpMapped:
    case Path::NormalMapped: {
        const auto lights=bumpBaseLights(p);
        if(p.material.useLightmap&&!p.skinBumpLights.empty())
            return i.program(a,VP,i.lightProgram(lightmapBumpVertex(selectedPath(p)==Path::LightMappedBumpSpecular),lights.data(),lights.size()),error)&&
                (p.material.engineHardware.atiFragmentShaders ||
                 i.program(a,FP,lightmapBumpFragment(selectedPath(p)==Path::LightMappedBumpSpecular),error));
        if(p.material.engineGame==material::EngineMaterialGame::Kotor1)
            return i.program(a,VP,i.lightProgram(path==Path::NormalMapped?k1_programs::Normal:k1_programs::Bump,
                lights.data(),lights.size()),error)&&i.program(a,FP,k1BumpFragment(p),error);
        if(!i.program(a,VP,i.lightProgram(k1_programs::Standard,lights.data(),lights.size()),error))return false;
        if(p.material.useLightmap&&!i.program(a,FP,selectedLightmapFragment(p,p.fog.mode),error))return false;
        return p.skinBumpLights.empty() || (i.program(a,VP,bumpVertex,error) &&
            i.program(a,FP,fixedFogFragment(FixedFragment::Bump,p.fog.mode),error));
    }
    default:return true;
    }
}
bool K1MaterialPass::draw(g::Api& a,const model::Mesh& mesh,const MeshDrawParameters& p,
    EngineMaterialState& state,g::UInt normalization,g::UInt vbo,g::Size count,const std::vector<model::EngineMeshDraw>& batches,std::uint64_t& calls,std::string& error) {
    auto& i=*impl_;auto& x=i.x;auto& f=i.fixed;LegacyGuard restore(a,x,p.projection.values.data(),p.modelView.values.data());
    f.PushClientAttrib(0x2);
    struct ClientState { FixedApi& f; ~ClientState(){f.PopClientAttrib();} } client{f};
    a.UseProgram(0);a.Disable(VP);a.Disable(FP);a.Disable(g::ColorMaterial);
    a.BindBuffer(g::ArrayBuffer,vbo);
    for(unsigned slot=0;slot<15;++slot)a.DisableVertexAttribArray(slot);
    f.EnableClientState(0x8074);f.VertexPointer(3,g::Float,sizeof(EngineRigidVertex),reinterpret_cast<const void*>(offsetof(EngineRigidVertex,position)));
    f.EnableClientState(0x8075);f.NormalPointer(g::Float,sizeof(EngineRigidVertex),reinterpret_cast<const void*>(offsetof(EngineRigidVertex,normal)));
    if(p.enginePrelightPool&&p.enginePrelightPool->active&&!p.engineOnlyGob&&p.lighting&&!p.engineCpuSkin){f.EnableClientState(0x8076);f.ColorPointer(4,g::Float,sizeof(EngineRigidVertex),reinterpret_cast<const void*>(offsetof(EngineRigidVertex,color)));}
    else f.DisableClientState(0x8076);
    for(unsigned unit=0;unit<6;++unit) {
        a.ActiveTexture(g::Texture0+unit);a.Disable(g::Texture2D);a.Disable(g::TextureCube);
        for(unsigned k=0;k<3;++k)a.Disable(0x0c60+k);
        f.ClientActiveTexture(g::Texture0+unit);f.DisableClientState(0x8078);
    }
    const auto uv=[&](unsigned unit,bool lightmap){f.ClientActiveTexture(g::Texture0+unit);f.EnableClientState(0x8078);f.TexCoordPointer(2,g::Float,sizeof(EngineRigidVertex),reinterpret_cast<const void*>(lightmap?offsetof(EngineRigidVertex,uv1):offsetof(EngineRigidVertex,uv0)));};
    if(mesh.mdxTexcoordOffsets[0]!=0xffffffffu)uv(0,false);
    f.MultiTexCoord4fv(g::Texture0,p.engineFlatCurrentTexcoord.data());f.ClientActiveTexture(g::Texture0);
    // Engine retained matrices are independent of the host context stack.
    for(unsigned unit=0;unit<4;++unit){a.ActiveTexture(g::Texture0+unit);x.MatrixMode(0x1702);x.PushMatrix();const auto matrix=unit==0&&p.textureAngleDegrees!=0?engineTextureRotation(p.textureAngleDegrees):state.textureMatrix(unit);x.LoadMatrixf(matrix.values.data());}
    struct TextureMatrices {g::Api& a;LegacyApi& x;~TextureMatrices(){for(unsigned unit=0;unit<4;++unit){a.ActiveTexture(g::Texture0+unit);x.MatrixMode(0x1702);x.PopMatrix();}a.ActiveTexture(g::Texture0);}} matrices{a,x};
    a.ActiveTexture(g::Texture0);x.MatrixMode(ModelView);
    state.setNormalizeNormals(p.fixedFunctionNormalizeNormals.value_or(state.normalizeNormals()));enabled(a,0x0ba1,state.normalizeNormals());
    enabled(a,g::Lighting,p.lighting);
    const std::array<float,4> white{{1,1,1,1}},zero{{0,0,0,1}};
    f.Color4fv(p.partHasOwner||!p.lighting?white.data():zero.data());
    const auto& ambient=p.enginePartMaterial->ambient;
    const auto& diffuse=p.enginePartMaterial->diffuse;
    const auto& emission=p.enginePartMaterial->emission;
    const float global[]={p.partHasOwner?p.sceneAmbient[0]:0,p.partHasOwner?p.sceneAmbient[1]:0,p.partHasOwner?p.sceneAmbient[2]:0,1};
    a.Materialfv(g::FrontAndBack,g::MaterialAmbient,ambient.data());a.Materialfv(g::FrontAndBack,g::MaterialDiffuse,diffuse.data());a.Materialfv(g::FrontAndBack,g::MaterialEmission,emission.data());a.LightModelfv(g::LightModelAmbient,global);
    x.PushMatrix();f.LoadIdentity();
    for(unsigned n=0;n<8;++n) {
        enabled(a,0x4000+n,n<p.lightCount);if(n>=p.lightCount)continue;
        const auto& light=p.lights[n];
        f.Lightfv(0x4000+n,0x1203,light.position.data());
        const float da[]={light.diffuse[0],light.diffuse[1],light.diffuse[2],1};
        const float am[]={light.ambient[0],light.ambient[1],light.ambient[2],1};
        const float sp[]={light.specular[0],light.specular[1],light.specular[2],1};
        f.Lightfv(0x4000+n,0x1201,da);f.Lightfv(0x4000+n,0x1200,am);f.Lightfv(0x4000+n,0x1202,sp);
        for(unsigned c=0;c<3;++c)f.Lightf(0x4000+n,0x1207+c,light.attenuation[c]);
    }
    x.PopMatrix();
    a.Enable(g::DepthTest);a.DepthFunc(g::Lequal);a.DepthMask(p.material.depthWrite);enabled(a,g::CullFace,p.cullBackfaces);a.CullFace(g::Back);a.FrontFace(model::transformHandedness(p.modelView)<0?g::CW:g::CCW);a.PolygonMode(g::FrontAndBack,p.wireframe?g::Line:g::Fill);
    enabled(a,g::Blend,p.material.blending);a.BlendEquationSeparate(g::FuncAdd,g::FuncAdd);
    const auto blend=[&](g::Enum s,g::Enum d){a.BlendFuncSeparate(s,d,s,d);};
    blend(p.material.blendFunction==material::BlendFunction::Replace?g::One:g::SrcAlpha,p.material.blendFunction==material::BlendFunction::Replace?g::Zero:p.material.blendFunction==material::BlendFunction::Additive?g::One:g::OneMinusSrcAlpha);
    enabled(a,g::AlphaTest,p.material.alphaTest);x.AlphaFunc(0x0204,p.material.alphaCutoff);
    const auto fogTint=p.material.blendFunction==material::BlendFunction::Additive?model::Vec3{}:p.fog.color;
    const float fog[]={fogTint.x,fogTint.y,fogTint.z,1};x.Fogfv(0x0b66,fog);x.Fogf(0x0b63,p.fog.start);x.Fogf(0x0b64,p.fog.end);x.Fogf(0x0b62,p.fog.density);x.Fogf(0x0b65,static_cast<float>(p.fog.mode==model::FogMode::Exponential?0x800:p.fog.mode==model::FogMode::ExponentialSquared?0x801:0x2601));enabled(a,Fog,p.fog.mode!=model::FogMode::Disabled);
    const auto bind=[&](unsigned unit,bool cube,g::UInt texture,bool repeat){if(repeat&&texture&&p.rebindEngineTexture){texture=p.rebindEngineTexture(texture,error);if(!texture)return false;}state.bind(unit,cube,texture);auto& target=state.fixedTextureUnits[unit];
        if(p.material.engineHardware.cubeMap)target.enabled[1]=cube;
        target.enabled[2]=false;target.enabled[cube?1:0]=texture!=0;
        a.ActiveTexture(g::Texture0+unit);
        // AurTextureBindTID disables cube sampling before binding a 2D texture.
        enabled(a,g::TextureCube,cube);
        a.BindTexture(cube?g::TextureCube:g::Texture2D,texture);enabled(a,cube?g::TextureCube:g::Texture2D,texture!=0);a.ActiveTexture(g::Texture0);return true;};
    const auto fp=[&](std::string_view program){const auto id=i.program(a,FP,program,error);if(!id)return false;x.BindProgramARB(FP,id);i.setLocalParameters(FP,id,0,state.fragmentConstants.data(),state.fragmentConstants.size());a.Enable(FP);if(selectedPath(p)!=Path::NV1xEMLM||p.material.engineHardware.atiFragmentShaders)state.bindFragmentProgram(program);return true;};
    const auto draw=[&](){
        if(p.material.engineGame==material::EngineMaterialGame::Kotor2) {
            a.DrawElements(g::Triangles,count,g::UnsignedInt,nullptr);++calls;return;
        }
        static constexpr g::Enum modes[]={0,1,3,4,5,6,7,8,9,2};
        for(const auto& batch:batches){a.DrawElements(modes[batch.primitive],static_cast<g::Size>(batch.indexCount),g::UnsignedInt,reinterpret_cast<const void*>(batch.firstIndex*sizeof(std::uint32_t)));++calls;}
    };
    const auto texgen=[&](unsigned unit,bool reflection=false){a.ActiveTexture(g::Texture0+unit);for(unsigned k=0;k<(p.environmentCube||reflection?3u:2u);++k){f.TexGeni(0x2000+k,0x2500,p.environmentCube||reflection?0x8512:0x2402);a.Enable(0x0c60+k);}if(p.environmentCube){auto rotation=p.worldFromEye;rotation.values[12]=rotation.values[13]=rotation.values[14]=0;x.MatrixMode(0x1702);f.MultMatrixf(rotation.values.data());x.MatrixMode(ModelView);}a.ActiveTexture(g::Texture0);};
    std::array<std::array<float,4>,96> constants{};
    constants[15]={{1,1,1,0}};constants[16]={{0,2,3,1}};constants[89]={{0,0,0,1}};
    for(unsigned row=0;row<3;++row)constants[92-row]={{p.worldFromEye.values[row],p.worldFromEye.values[4+row],p.worldFromEye.values[8+row],p.worldFromEye.values[12+row]}};
    for(unsigned row=0;row<3;++row)constants[93+row]=p.enginePartMaterial->vertex[row];
    const auto setLights=[&](const PreviewLight* lights,std::size_t lightCount) {
        for(unsigned n=0;n<lightCount;++n) {
            const auto& light=lights[n];const auto slot=LightParameterSlots[n];auto& pos=constants[slot];
            for(unsigned row=0;row<3;++row)pos[row]=p.worldFromEye.values[row]*light.position[0]+
                p.worldFromEye.values[4+row]*light.position[1]+p.worldFromEye.values[8+row]*light.position[2]+
                p.worldFromEye.values[12+row]*light.position[3];
            pos[3]=light.position[3];
            constants[slot+1]={{light.attenuation[0],light.attenuation[1],light.attenuation[2],0}};
            constants[slot+2]={{light.ambient[0],light.ambient[1],light.ambient[2],1}};
            constants[slot+3]={{light.diffuse[0],light.diffuse[1],light.diffuse[2],1}};
        }
    };
    const auto vp=[&](std::string_view program){const auto id=i.program(a,VP,program,error);if(!id)return false;x.BindProgramARB(VP,id);i.setLocalParameters(VP,id,0,constants.data(),constants.size());a.Enable(VP);return true;};
    const g::UInt slots[]={0,2,8,9,12,13,14};const g::Int sizes[]={3,3,2,2,3,3,3};const std::size_t offsets[]={offsetof(EngineRigidVertex,position),offsetof(EngineRigidVertex,normal),offsetof(EngineRigidVertex,uv0),offsetof(EngineRigidVertex,uv1),offsetof(EngineRigidVertex,basis4),offsetof(EngineRigidVertex,basis5),offsetof(EngineRigidVertex,basis6)};
    const auto attributes=[&](){for(unsigned n=0;n<7;++n){a.EnableVertexAttribArray(slots[n]);a.VertexAttribPointer(slots[n],sizes[n],g::Float,0,sizeof(EngineRigidVertex),reinterpret_cast<const void*>(offsets[n]));}const float current[]={0,0,0,1};a.VertexAttrib4fv(10,current);a.VertexAttrib4fv(11,current);};
    const auto cleanup=[&](){state.finishFragmentCommand(0,true);a.Disable(FP);x.BindProgramARB(FP,0);for(unsigned unit=0;unit<4;++unit){state.bind(unit,false,0);a.ActiveTexture(g::Texture0+unit);a.BindTexture(g::Texture2D,0);}a.ActiveTexture(g::Texture0);};
    const auto disableBump=[&](){
        state.finishFragmentCommand(13,true);a.Disable(FP);
        if(!p.material.engineHardware.atiFragmentShaders) {
            // NVIDIA DisableCombiners also clears environment texgen and flags.
            state.fixedTextureUnits[1].texgenEnabled={};
            state.fixedEnvironmentMap=state.fixedSecondTexture=false;
        }
    };
    // PartTriMesh::Mat's first Bind precedes the helper's command-specific binds.
    if(!bind(0,false,p.diffuseTexture,false))return false;
    x.TexEnvi(0x2300,0x2200,0x2100);
    const auto selected=selectedPath(p);
    const auto path=unwrappedPath(selected);
    const bool environmentShader=path==Path::EMLM ||
        (path==Path::EnvironmentMapped&&p.material.engineHardware.nv1xLevelShaders);
    const auto vertex=ordinaryVertexProgram(selected);
    if(!vertex.empty()) {
        // Render*VP enables Standard/Cube, then calls the same fixed helper.
        // Texgen and texture matrices do not replace the VP's coordinates.
        attributes();setLights(p.lights.data(),std::min(p.lightCount,p.lights.size()));
        if(mesh.mdxTexcoordOffsets[0]==0xffffffffu) {
            a.DisableVertexAttribArray(8);a.VertexAttrib4fv(8,p.engineFlatCurrentTexcoord.data());
        }
        constants[15]={{0,0,1,0}};
        if(!vp(i.lightProgram(vertex,p.lights.data(),std::min(p.lightCount,p.lights.size()))))return false;
    }
    if(path==Path::LightMapped||environmentShader||
       ((path==Path::LightMappedBumpSpecular||path==Path::LightMappedBumpDiffuse)&&p.skinBumpLights.empty()))
        state.fixedSecondTexture=true;
    if(environmentShader)state.fixedEnvironmentMap=true;
    if(path==Path::Flat||path==Path::BumpmapFallback) {
        if(path==Path::BumpmapFallback){a.Disable(g::AlphaTest);blend(g::One,g::Zero);}
        else if(p.material.renderPath==Path::BumpMapped||p.material.renderPath==Path::NormalMapped)
            blend(g::SrcAlpha,g::OneMinusSrcAlpha);
        draw();
        if(path==Path::BumpmapFallback){blend(g::SrcAlpha,g::OneMinusSrcAlpha);a.Enable(g::AlphaTest);}
    }
    else if(path==Path::LightMapped){blend(g::SrcAlpha,g::OneMinusSrcAlpha);uv(1,true);if(!bind(0,false,p.diffuseTexture,true)||!bind(1,p.lightmapCube,p.lightmapTexture,true)||!fp(selectedLightmapFragment(p,p.fog.mode)))return false;draw();}
    else if(path==Path::EnvironmentMapped&&!p.material.engineHardware.nv1xLevelShaders) {
        // RenderEnvironmentMapped's default two-pass route draws the lit
        // environment first, then blends diffuse over it using texture alpha.
        a.Disable(g::AlphaTest);blend(g::SrcAlpha,g::OneMinusSrcAlpha);
        texgen(0);
        if(!bind(0,p.environmentCube,p.environmentTexture,true))return false;
        draw();
        a.ActiveTexture(g::Texture0);
        x.MatrixMode(0x1702);
        const auto matrix=p.textureAngleDegrees!=0?engineTextureRotation(p.textureAngleDegrees):state.textureMatrix(0);
        x.LoadMatrixf(matrix.values.data());x.MatrixMode(ModelView);
        for(unsigned axis=0;axis<3;++axis)a.Disable(0x0c60+axis);
        a.Disable(g::TextureCube);
        if(!bind(0,false,p.diffuseTexture,true))return false;
        draw();
        if(p.material.engineHardware.cubeMap) {
            a.BindTexture(g::TextureCube,0);state.bind(0,true,0);
        }
        a.Enable(g::AlphaTest);
    }
    else if(path==Path::EnvironmentMapped||path==Path::EMLM){const bool lm=path==Path::EMLM;a.Disable(g::AlphaTest);if(lm)uv(1,true);if(!bind(0,false,p.diffuseTexture,true)||!bind(lm?2:1,p.environmentCube,p.environmentTexture,true))return false;if(lm&&!bind(1,p.lightmapCube,p.lightmapTexture,true))return false;texgen(lm?2:1);state.fragmentConstants[0]={{1,1,1,p.material.environmentOpacity}};if(!fp(environmentFragment(p,lm)))return false;draw();a.Enable(g::AlphaTest);}
    else if(path==Path::NV1xEMLM){
        // Engine NV1x caller excludes owned parts, then issues26/32/21/32.
        if(p.material.engineHardware.nv1xLevelShaders&&!p.partHasOwner){
            if(!p.diffuseTexture||!p.lightmapTexture||!p.environmentTexture)draw();
            else {
                a.Disable(g::AlphaTest);a.Disable(VP);blend(g::One,g::Zero);uv(1,true);
                if(!bind(0,false,p.diffuseTexture,true)||!bind(1,p.lightmapCube,p.lightmapTexture,true)||!fp(selectedLightmapFragment(p,p.fog.mode)))return false;
                draw();if(p.material.engineHardware.atiFragmentShaders)state.disableFragmentProgram();a.Disable(FP);a.ActiveTexture(g::Texture1);a.Disable(g::Texture2D);a.Disable(g::TextureCube);a.ActiveTexture(g::Texture0);f.ClientActiveTexture(g::Texture1);f.DisableClientState(0x8078);f.ClientActiveTexture(g::Texture0);blend(g::One,g::One);
                if(!p.material.engineHardware.atiFragmentShaders){
                    if(!bind(0,false,p.diffuseTexture,true)||!bind(1,p.environmentCube,p.environmentTexture,true))return false;
                    texgen(1);x.Fogfv(0x0b66,zero.data());state.fragmentConstants[0]={{1,1,1,1}};
                    if(!fp(nv1xFragment(p,true)))return false;
                }
                // In the ATI dispatcher command21 is a literal no-op, so
                // the second RenderFlat retains fixed unit0 texturing.
                draw();if(p.material.engineHardware.atiFragmentShaders)state.disableFragmentProgram();a.Disable(FP);a.ActiveTexture(g::Texture1);a.Disable(g::Texture2D);a.Disable(g::TextureCube);for(unsigned k=0;k<3;++k)a.Disable(0x0c60+k);a.ActiveTexture(g::Texture0);x.Fogfv(0x0b66,fog);a.Enable(g::AlphaTest);blend(g::SrcAlpha,g::OneMinusSrcAlpha);
            }
        }
    }
    else if(path==Path::LightMappedNoShaders){
        // RenderLightMappedNoShaders0x3460ac: the engine missing-resource
        // branch is RenderFlat; otherwise keep its fixed multipass blending.
        if(!p.diffuseTexture||!p.lightmapTexture)draw();
        else {
            f.Color4fv(white.data());a.Disable(g::Lighting);
            if(p.material.engineHardware.multitexture&&!p.material.engineMaterialEnvironmentAvailable){
                blend(g::SrcAlpha,g::OneMinusSrcAlpha);
                if(!bind(0,false,p.lightmapTexture,true))return false;
                x.TexEnvi(0x2300,0x2200,0x2101); // GL_DECAL, as in RenderLightMappedNoShaders
                if(!bind(1,false,p.diffuseTexture,true))return false;
                a.ActiveTexture(g::Texture1);x.TexEnvi(0x2300,0x2200,0x2100);a.ActiveTexture(g::Texture0);uv(0,true);uv(1,false);draw();
                uv(0,false);uv(1,true);f.ClientActiveTexture(g::Texture1);f.DisableClientState(0x8078);f.ClientActiveTexture(g::Texture0);a.ActiveTexture(g::Texture1);a.Disable(g::Texture2D);x.TexEnvi(0x2300,0x2200,0x2100);a.ActiveTexture(g::Texture0);x.TexEnvi(0x2300,0x2200,0x2100);if(!bind(0,false,p.diffuseTexture,true))return false;
            } else {
                if(!bind(0,false,p.diffuseTexture,true))return false;
                blend(g::One,g::Zero);draw();
                if(!bind(0,false,p.lightmapTexture,true))return false;
                blend(0x0306,g::Zero);uv(0,true);draw();uv(0,false);
                if(p.material.engineMaterialEnvironmentAvailable&&p.material.engineHardware.cubeMap){
                    a.Disable(g::AlphaTest);if(!bind(0,false,p.diffuseTexture,true))return false;blend(g::Zero,g::One);draw();
                    if(!bind(0,p.environmentCube,p.environmentTexture,true))return false;
                    blend(0x0305,g::One);texgen(0,true);draw();for(unsigned k=0;k<3;++k)a.Disable(0x0c60+k);a.Enable(g::AlphaTest);
                }
            }
            f.Color4fv(zero.data());a.Enable(g::Lighting);blend(g::SrcAlpha,g::OneMinusSrcAlpha);
        }
    }
    else {
        if(path==Path::EMBM){
            setLights(p.lights.data(),std::min(p.lightCount,p.lights.size()));
            attributes();a.Enable(g::Blend);a.Disable(g::AlphaTest);a.Disable(Fog);blend(g::One,g::Zero);
            if(p.material.engineWaterAlpha==1.0f){
                if(!vp(litStandard(i,p)))return false;
                const bool lightmapped=p.diffuseTexture&&p.material.useLightmap&&p.lightmapTexture;
                if(lightmapped){
                    state.fixedSecondTexture=true;
                    if(!bind(0,false,p.diffuseTexture,true)||!bind(1,p.lightmapCube,p.lightmapTexture,true)||!fp(selectedLightmapFragment(p,model::FogMode::Disabled)))return false;
                }
                else {cleanup();if(!bind(0,false,p.diffuseTexture,true))return false;}
                draw();
                if(lightmapped){
                    state.finishFragmentCommand(32,true);
                    a.ActiveTexture(g::Texture1);a.Disable(g::Texture2D);a.Disable(g::TextureCube);a.ActiveTexture(g::Texture0);
                }
                state.disableFragmentProgram();a.Disable(FP);
            }
            const auto reflectionTextureState=state.fixedTextureUnits;
            // Command29 binds normalization cubes only in the ATI dispatcher.
            // NVIDIA passes the interpolated basis and eye vector directly
            // to DOT_PRODUCT_REFLECT_CUBE_MAP, with the environment on unit3.
            i.makeLookup(a,state);
            if(!bind(0,false,p.bumpTexture,true))return false;
            const bool ati=p.material.engineHardware.atiFragmentShaders;
            if(ati)for(unsigned unit=1;unit<=4;++unit)if(!bind(unit,true,normalization,false))return false;
            if(!bind(ati?5:3,true,p.environmentTexture,true))return false;
            constants[15]={{1,0,1,0}};
            if(p.material.engineWaterAlpha<1.0f){state.fragmentConstants[0]={{1,1,1,p.material.engineWaterAlpha}};blend(g::SrcAlpha,g::OneMinusSrcAlpha);}
            else blend(0x0305,g::One);
            if(!vp(k1_programs::shinyVertex(ati))||!fp(shinyFragment(p)))return false;
            draw();cleanup();disableBump();
            if(p.fog.mode!=model::FogMode::Disabled){enabled(a,Fog,true);blend(g::SrcAlpha,g::OneMinusSrcAlpha);if(!vp(k1_programs::StandardFog)||!fp(skin_programs::FogFragment))return false;
            draw();}
            // RenderEMBM's GL_ENABLE_BIT pop restores enables, not bindings.
            for(unsigned unit=0;unit<state.fixedTextureUnits.size();++unit) {
                state.fixedTextureUnits[unit].enabled=reflectionTextureState[unit].enabled;
                state.fixedTextureUnits[unit].texgenEnabled=reflectionTextureState[unit].texgenEnabled;
            }
            if(!ati) {
                // The final NVIDIA command0 disables unit1 again.
                state.fixedTextureUnits[1].enabled[0]=state.fixedTextureUnits[1].enabled[1]=false;
                state.fixedTextureUnits[1].texgenEnabled={};
            }
            cleanup();a.Enable(g::AlphaTest);blend(g::SrcAlpha,g::OneMinusSrcAlpha);
        }else if(path==Path::LightMappedBumpSpecular || path==Path::LightMappedBumpDiffuse ||
                 path==Path::BumpMapped || path==Path::NormalMapped) {
            attributes();
            const auto baseLights=bumpBaseLights(p);
            setLights(baseLights.data(),baseLights.size());
            const bool combined=p.material.useLightmap&&!p.skinBumpLights.empty();
            const bool k1=p.material.engineGame==material::EngineMaterialGame::Kotor1;
            const bool normal=k1&&path==Path::NormalMapped;
            // The specular helper reads its restore flag after disabling alpha testing.
            const bool restoreAlphaTest=p.material.alphaTest&&(!k1||path!=Path::LightMappedBumpSpecular);
            // K1's ATI dispatcher has no cases for lightmapped bump commands
            // 8/9. It leaves Mat's diffuse binding and fixed fragment stage intact.
            const bool atiLightmap=combined&&p.material.engineHardware.atiFragmentShaders;
            if(combined)a.Disable(Fog);
            if(k1) {
                a.Disable(g::AlphaTest);blend(g::SrcAlpha,g::OneMinusSrcAlpha);
            } else if(!combined) {
                if(!vp(i.lightProgram(k1_programs::Standard,baseLights.data(),baseLights.size())))return false;
                if(p.material.useLightmap) {
                    if(!bind(1,false,p.lightmapTexture,true) || !fp(selectedLightmapFragment(p,p.fog.mode)))return false;
                }
                draw();
                a.Disable(g::AlphaTest);a.Enable(g::Blend);a.Disable(Fog);
                a.BlendFuncSeparate(g::One,g::One,g::Zero,g::One);
                x.Fogfv(0x0b66,zero.data());
            }
            if(atiLightmap) {
                a.Disable(FP);
            } else if(normal) {
                if(!bind(0,false,p.diffuseTexture,true)||!bind(1,false,p.bumpTexture,true)||
                   !bind(2,true,normalization,false)||!bind(3,true,normalization,false))return false;
            } else if(!bind(0,false,p.bumpTexture,true) || !bind(1,true,normalization,false) ||
                      !bind(2,!combined,combined?p.lightmapTexture:normalization,combined) ||
                      !bind(3,false,p.diffuseTexture,true))return false;
            const auto local=[&](model::Vec3 q){return engineRotate(engineInverse(p.enginePartOrientation),
                {q.x-p.enginePartPosition.x,q.y-p.enginePartPosition.y,q.z-p.enginePartPosition.z});};
            const auto camera=local({p.worldFromEye.values[12],p.worldFromEye.values[13],p.worldFromEye.values[14]});
            constants[13]={{camera.x,camera.y,camera.z,1}};
            const std::array<float,3> authoredDiffuse{{mesh.diffuse.x,mesh.diffuse.y,mesh.diffuse.z}};
            for(const auto& light:p.skinBumpLights) {
                const auto position=local(light.position);
                constants[12]={{position.x,position.y,position.z,1}};
                constants[14]={{1,0,9.0f/(2.0f*light.radius*light.radius),1}};
                state.bumpVertexConstants={{constants[12],constants[13],constants[14]}};
                for(unsigned c=0;c<3;++c) {
                    state.fragmentConstants[0][c]=light.color[c]*p.material.engineSpecularColor[c]*p.material.engineSpecularBumpIntensity;
                    const float bumpDiffuse=k1?authoredDiffuse[c]:diffuse[c];
                    state.fragmentConstants[1][c]=light.color[c]*bumpDiffuse*
                        (path==Path::LightMappedBumpDiffuse?1.0f:p.material.engineDiffuseBumpIntensity);
                }
                state.fragmentConstants[0][3]=state.fragmentConstants[1][3]=1;
                const auto& vertex=combined?i.lightProgram(lightmapBumpVertex(path==Path::LightMappedBumpSpecular),baseLights.data(),baseLights.size()):
                    k1?i.lightProgram(normal?k1_programs::Normal:k1_programs::Bump,baseLights.data(),baseLights.size()):bumpVertex;
                if(!vp(vertex))return false;
                if(!atiLightmap) {
                    const auto& fragment=combined?lightmapBumpFragment(path==Path::LightMappedBumpSpecular):
                        k1?k1BumpFragment(p):fixedFogFragment(FixedFragment::Bump,p.fog.mode);
                    if(!fp(fragment))return false;
                }
                draw();
                if(k1&&restoreAlphaTest)a.Enable(g::AlphaTest);
            }
            x.Fogfv(0x0b66,fog);
            if(k1) {
                if(combined)state.finishFragmentCommand(32,true);
                disableBump();
                if(combined) {
                    cleanup();
                    // Only the diffuse helper restores Texture0 after command0.
                    if(path==Path::LightMappedBumpDiffuse&&!bind(0,false,p.diffuseTexture,true))return false;
                }
            } else cleanup();
            a.Disable(VP);
            enabled(a,g::AlphaTest,restoreAlphaTest);
        }
    }

    // These helpers finish with dispatcher32/37, retaining the bound program.
    if(path==Path::LightMapped||environmentShader||
       ((path==Path::LightMappedBumpSpecular||path==Path::LightMappedBumpDiffuse)&&p.skinBumpLights.empty()))
        state.finishFragmentCommand(path==Path::EMLM?37u:32u,true);
    state.alphaTestEnabled=a.IsEnabled(g::AlphaTest)!=0;
    a.GetFloatv(g::AlphaTestRef,&state.alphaReference);
    return true;
}
void K1MaterialPass::shutdown(){auto& i=*impl_;if(i.lookup){i.fixed.DeleteTextures(1,&i.lookup);i.lookup=0;}i.shutdown();}
} // namespace neomdl::render
