#pragma once
#include <array>
#include <string>
// K1 Desktop i386 engine rigid vertex programs. The ARB bodies also occur byte for
// byte in the K2 Desktop packed. These rigid bodies have no existing
// SkinMaterialPrograms definition; fragment programs and lighting snippets are
// reused from that shared renderer header by K1MaterialPass.
// Only vertex input bindings and env-to-local constant bindings are relocated.
// Engine VertexProgram::Enable appends lighting snippets as requested, then END.
namespace neomdl::render::k1_programs {
// K1 source 0x489ce8.
inline constexpr char Standard[] = R"ENGINE(!!ARBvp1.0
PARAM mvMatrix[4] = { state.matrix.modelview[0] };
PARAM mvpMatrix[4] = { state.matrix.mvp };
TEMP vTemp;
TEMP vReg0, vReg1, vReg2, vReg3;
TEMP vReg10;
TEMP vNormalWorld;
ALIAS vFinalColour = vTemp;
DP4   result.position.x, mvpMatrix[0], vertex.attrib[0];
DP4   result.position.y, mvpMatrix[1], vertex.attrib[0];
DP4   result.position.z, mvpMatrix[2], vertex.attrib[0];
DP4   result.position.w, mvpMatrix[3], vertex.attrib[0];
DP4   vReg10.x, mvMatrix[0], vertex.attrib[0];
DP4   vReg10.y, mvMatrix[1], vertex.attrib[0];
DP4   vReg10.z, mvMatrix[2], vertex.attrib[0];
DP4   vReg10.w, mvMatrix[3], vertex.attrib[0];
DP3   vNormalWorld.x, mvMatrix[0], vertex.attrib[2];
DP3   vNormalWorld.y, mvMatrix[1], vertex.attrib[2];
DP3   vNormalWorld.z, mvMatrix[2], vertex.attrib[2];
DP3	vReg0.x, vReg10, vReg10;
RSQ	vReg0.x, vReg0.x;
RCP	vReg0.x, vReg0.x;
MOV result.fogcoord, vReg0.x;
MOV   result.texcoord[0], vertex.attrib[8];
MOV   result.texcoord[1], vertex.attrib[9];
MOV   result.texcoord[2], vertex.attrib[10];
MOV   result.texcoord[3], vertex.attrib[11];
MOV result.color, program.local[15].wwwz;
)ENGINE";
// Odyssey szStandardCubeVPARB / szStandardLightmapCubeVPARB share the
// Standard transform and lighting inputs. They replace only the environment
// coordinate with a world-space reflection of the unnormalized rigid normal.
inline const std::string& standardEnvironmentVertex(bool lightmap) {
    static const std::array<std::string,2> sources=[] {
        std::array<std::string,2> result{{Standard,Standard}};
        for(unsigned index=0;index<result.size();++index) {
            auto& text=result[index];
            text.insert(text.find("ALIAS vFinalColour"),"TEMP vReg4;\n");
            text.insert(text.find("MOV   result.texcoord[0]"),
                "DP3 vReg0.x, vNormalWorld, -vReg10;\n"
                "MUL vReg1, vReg0.x, vNormalWorld;\n"
                "MUL vReg2, vReg1, program.local[16].y;\n"
                "ADD vReg3, vReg10, vReg2;\n"
                "DP3 vReg3.w, vReg3, vReg3;\n"
                "RSQ vReg3.w, vReg3.w;\n"
                "MUL vReg3, vReg3, vReg3.w;\n"
                "DP3 vReg4.x, program.local[92], vReg3;\n"
                "DP3 vReg4.y, program.local[91], vReg3;\n"
                "DP3 vReg4.z, program.local[90], vReg3;\n"
                "MOV vReg4.w, program.local[16].w;\n");
            const auto input="vertex.attrib["+std::to_string(9+index)+"]";
            text.replace(text.find(input),input.size(),"vReg4");
        }
        return result;
    }();
    return sources[lightmap?1:0];
}
// K1 source 0x488d64.
inline constexpr char StandardFog[] = R"ENGINE(!!ARBvp1.0
PARAM const0 = 0.0;
PARAM const1 = 1.0;
PARAM mvMatrix[4] = { state.matrix.modelview[0] };
PARAM mvpMatrix[4] = { state.matrix.mvp };
TEMP vTemp;
TEMP vReg0, vReg1, vReg2, vReg3;
TEMP vReg10;
TEMP vNormalWorld;
ALIAS vFinalColour = vTemp;
DP4   result.position.x, mvpMatrix[0], vertex.attrib[0];
DP4   result.position.y, mvpMatrix[1], vertex.attrib[0];
DP4   result.position.z, mvpMatrix[2], vertex.attrib[0];
DP4   result.position.w, mvpMatrix[3], vertex.attrib[0];
DP4   vReg10.x, mvMatrix[0], vertex.attrib[0];
DP4   vReg10.y, mvMatrix[1], vertex.attrib[0];
DP4   vReg10.z, mvMatrix[2], vertex.attrib[0];
DP4   vReg10.w, mvMatrix[3], vertex.attrib[0];
DP3   vNormalWorld.x, mvMatrix[0], vertex.attrib[2];
DP3   vNormalWorld.y, mvMatrix[1], vertex.attrib[2];
DP3   vNormalWorld.z, mvMatrix[2], vertex.attrib[2];
DP3	vReg0.x, vReg10, vReg10;
RSQ	vReg0.x, vReg0.x;
RCP	vReg0.x, vReg0.x;
ADD	vReg0.x, -state.fog.params.y, vReg0;
MOV    result.color.xyz, state.fog.color;
MUL	result.color.w, vReg0.x, state.fog.params.w;
MOV result.fogcoord, const1;
)ENGINE" "END\n";
// K1 source 0x48a270 + ATI suffix 0x48a130.
inline constexpr char Shiny[] = R"ENGINE(!!ARBvp1.0
ATTRIB vTex0 = vertex.attrib[8];
ATTRIB vTex4 = vertex.attrib[12];
ATTRIB vTex5 = vertex.attrib[13];
ATTRIB vTex6 = vertex.attrib[14];
PARAM mvMatrix[4] = { state.matrix.modelview };
PARAM mvpMatrix[4] = { state.matrix.mvp };
TEMP vReg1, vReg3, vReg10;
TEMP vReg0;
TEMP vFinalColour;
DP4   result.position.x, mvpMatrix[0], vertex.attrib[0];
DP4   result.position.y, mvpMatrix[1], vertex.attrib[0];
DP4   result.position.z, mvpMatrix[2], vertex.attrib[0];
DP4   result.position.w, mvpMatrix[3], vertex.attrib[0];
DP3   vReg1.x, mvMatrix[0], vTex4; DP3   vReg10.x, mvMatrix[0], vTex5; DP3   vReg3.x, mvMatrix[0], vTex6; DP3   vReg1.y, mvMatrix[1], vTex4; DP3   vReg10.y, mvMatrix[1], vTex5; DP3   vReg3.y, mvMatrix[1], vTex6; DP3   vReg1.z, mvMatrix[2], vTex4; DP3   vReg10.z, mvMatrix[2], vTex5; DP3   vReg3.z, mvMatrix[2], vTex6; DP3   result.texcoord[1].x, program.local[92], vReg1; DP3   result.texcoord[1].y, program.local[92], vReg10; DP3   result.texcoord[1].z, program.local[92], vReg3; DP3   result.texcoord[2].x, program.local[91], vReg1; DP3   result.texcoord[2].y, program.local[91], vReg10; DP3   result.texcoord[2].z, program.local[91], vReg3; DP3   result.texcoord[3].x, program.local[90], vReg1; DP3   result.texcoord[3].y, program.local[90], vReg10; DP3   result.texcoord[3].z, program.local[90], vReg3; DP4   vReg10.x, vertex.attrib[0], mvMatrix[0] ;
DP4   vReg10.y, vertex.attrib[0], mvMatrix[1] ;
DP4   vReg10.z, vertex.attrib[0], mvMatrix[2] ;
DP4   vReg10.w, vertex.attrib[0], mvMatrix[3] ;
DP3	vReg1.x, vReg10, vReg10;
RSQ	vReg1.x, vReg1.x;
RCP	vReg1.x, vReg1.x;
MOV result.fogcoord, vReg1.x;
RCP   vReg10.w, vReg10.w           ;
MUL   vReg10.xyz, vReg10, -vReg10.w    ;
MOV   result.texcoord[0], vTex0;
MOV   result.color, program.local[15].x;
DP3   result.texcoord[4].x, vReg10, program.local[92];
DP3   result.texcoord[4].y, vReg10, program.local[91];
DP3   result.texcoord[4].z, vReg10, program.local[90];
)ENGINE" "END\n";
// Odyssey selects szBumpyShinyVPARB_NV instead of the ATI suffix above.
// NV texture-shader stages carry the eye vector in texcoord[1..3].w.
inline const std::string& shinyVertex(bool ati) {
    static const std::array<std::string,2> sources=[] {
        std::array<std::string,2> result{{Shiny,Shiny}};
        const auto at=result[0].find("DP3   result.texcoord[4].x");
        result[0].replace(at,result[0].size()-at,
            "DP3 result.texcoord[1].w, vReg10, program.local[92];\n"
            "DP3 result.texcoord[2].w, vReg10, program.local[91];\n"
            "DP3 result.texcoord[3].w, vReg10, program.local[90];\nEND\n");
        return result;
    }();
    return sources[ati?1:0];
}
// GLRender::EnableCombiners commands29/24: the texture shader transforms
// the sampled normal by the interpolated basis, then reflects the eye vector.
// The combiner copies environment RGB and constant alpha, not texture alpha.
inline constexpr char ShinyFragmentNV[] = R"ARB(!!ARBfp1.0
TEMP bump, normal, eye, reflection, amount, environment;
TEX bump, fragment.texcoord[0], texture[0], 2D;
MAD bump.xyz, bump, 2.0, -1.0;
DP3 normal.x, fragment.texcoord[1], bump;
DP3 normal.y, fragment.texcoord[2], bump;
DP3 normal.z, fragment.texcoord[3], bump;
MOV eye.x, fragment.texcoord[1].w;
MOV eye.y, fragment.texcoord[2].w;
MOV eye.z, fragment.texcoord[3].w;
DP3 amount.x, normal, eye;
DP3 amount.y, normal, normal;
ADD amount.x, amount.x, amount.x;
MUL reflection.xyz, normal, amount.x;
MAD reflection.xyz, -eye, amount.y, reflection;
TEX environment, reflection, texture[3], CUBE;
MOV result.color.rgb, environment;
MOV result.color.a, program.local[0].a;
END
)ARB";
// K1 source 0x48aff0.
inline constexpr char Bump[] = R"ENGINE(!!ARBvp1.0
PARAM mvMatrix[4] = { state.matrix.modelview[0] };
PARAM mvpMatrix[4] = { state.matrix.mvp };
TEMP vReg10, vLength, vTemp;
TEMP vReg0, vReg1, vReg2, vReg3;
ALIAS vNormalWorld = vLength;
ALIAS vFinalColour = vTemp;
PARAM fogParams = state.fog.params;
DP4   result.position.x, mvpMatrix[0], vertex.attrib[0];
DP4   result.position.y, mvpMatrix[1], vertex.attrib[0];
DP4   result.position.z, mvpMatrix[2], vertex.attrib[0];
DP4   result.position.w, mvpMatrix[3], vertex.attrib[0];
SUB  vReg10, program.local[12], vertex.attrib[0];
DP3   vReg10.w, vReg10, vReg10;
RSQ   vLength.w, vReg10.w;
DST vTemp, vReg10.wwww, vLength.wwww;
DP3 vTemp.w, vTemp, program.local[14];
RCP vTemp.w, vTemp.w;
MOV   result.color.secondary, vTemp.wwww;
MUL   vReg10, vReg10, vLength.w;
DP3   result.texcoord[1].x, vertex.attrib[12], vReg10;
DP3   result.texcoord[1].y, vertex.attrib[13], vReg10;
DP3   result.texcoord[1].z, vertex.attrib[14], vReg10;
MOV   result.texcoord[1].w, 1;
SUB vTemp, program.local[13], vertex.attrib[0];
DP3   vTemp.w, vTemp, vTemp;
RSQ   vTemp.w, vTemp.w;
MUL   vTemp, vTemp, vTemp.w;
ADD vTemp, vTemp,vReg10;
DP3   result.texcoord[2].x, vertex.attrib[12], vTemp;
DP3   result.texcoord[2].y, vertex.attrib[13], vTemp;
DP3   result.texcoord[2].z, vertex.attrib[14], vTemp;
MOV   result.texcoord[2].w, 1;
DP3   vNormalWorld.x, mvMatrix[0], vertex.attrib[2];
DP3   vNormalWorld.y, mvMatrix[1], vertex.attrib[2];
DP3   vNormalWorld.z, mvMatrix[2], vertex.attrib[2];
MOV   result.texcoord[0], vertex.attrib[8];
MOV   result.texcoord[3], vertex.attrib[8];
DP4   vReg10.x, mvMatrix[0], vertex.attrib[0];
DP4   vReg10.y, mvMatrix[1], vertex.attrib[0];
DP4   vReg10.z, mvMatrix[2], vertex.attrib[0];
DP4   vReg10.w, mvMatrix[3], vertex.attrib[0];
DP3	vReg0.x, vReg10, vReg10;
RSQ	vReg0.x, vReg0.x;
RCP	vReg0.x, vReg0.x;
MOV result.fogcoord.x, vReg0.x;
)ENGINE";
// Odyssey szNormalmapVPARB, with only input and constant bindings relocated.
inline constexpr char Normal[] = R"ENGINE(!!ARBvp1.0
PARAM mvMatrix[4] = { state.matrix.modelview[0] };
PARAM mvpMatrix[4] = { state.matrix.mvp };
TEMP vReg10, vLength, vTemp;
TEMP vReg0, vReg1, vReg2, vReg3;
ALIAS vNormalWorld = vLength;
ALIAS vFinalColour = vTemp;
DP4   result.position.x, mvpMatrix[0], vertex.attrib[0];
DP4   result.position.y, mvpMatrix[1], vertex.attrib[0];
DP4   result.position.z, mvpMatrix[2], vertex.attrib[0];
DP4   result.position.w, mvpMatrix[3], vertex.attrib[0];
SUB  vReg10, program.local[12], vertex.attrib[0];
DP3   vReg10.w, vReg10, vReg10;
RSQ   vLength.w, vReg10.w;
DST vTemp, vReg10.wwww, vLength.wwww;
DP3 vTemp.w, vTemp, program.local[14];
RCP vTemp.w, vTemp.w;
MOV   result.color.secondary, vTemp.wwww;
MUL   vReg10, vReg10, vLength.w;
MOV   result.texcoord[2], vReg10;
MOV   result.texcoord[2].w, 1;
SUB vTemp, program.local[13], vertex.attrib[0];
DP3   vTemp.w, vTemp, vTemp;
RSQ   vTemp.w, vTemp.w;
MUL   vTemp, vTemp, vTemp.w;
ADD vTemp, vTemp,vReg10;
MOV   result.texcoord[3], vTemp;
MOV   result.texcoord[3].w, 1;
DP4   vReg10.x, mvMatrix[0], vertex.attrib[0];
DP4   vReg10.y, mvMatrix[1], vertex.attrib[0];
DP4   vReg10.z, mvMatrix[2], vertex.attrib[0];
DP4   vReg10.w, mvMatrix[3], vertex.attrib[0];
DP3   vNormalWorld.x, mvMatrix[0], vertex.attrib[2];
DP3   vNormalWorld.y, mvMatrix[1], vertex.attrib[2];
DP3   vNormalWorld.z, mvMatrix[2], vertex.attrib[2];
DP3	vTemp.x, vReg10, vReg10;
RSQ	vTemp.x, vTemp.x;
RCP	vTemp.x, vTemp.x;
MOV result.fogcoord, vTemp.x;
MOV   result.texcoord[0], vertex.attrib[8];
MOV   result.texcoord[1], vertex.attrib[9];
)ENGINE";

// K1 commands6/7 are not K2's skin bump shader. NV command6 has a
// 16th-power specular term; ATI has an 8th-power term. NV command7
// outputs the normal/light dot product directly.
inline const std::string& bumpFragment(bool ati,bool normalMap) {
    static const auto sources=[] {
        std::array<std::array<std::string,2>,2> result;
        for(unsigned ati=0;ati<2;++ati)for(unsigned normalMap=0;normalMap<2;++normalMap) {
            auto& s=result[ati][normalMap];
            s="!!ARBfp1.0\nTEMP normal, direction, halfVector, base, amount, diffuse, specular, color;\n";
            if(normalMap)s+=
                "TEX base, fragment.texcoord[0], texture[0], 2D;\n"
                "TEX normal, fragment.texcoord[1], texture[1], 2D;\n"
                "TEX direction, fragment.texcoord[2], texture[2], CUBE;\n"
                "TEX halfVector, fragment.texcoord[3], texture[3], CUBE;\n";
            else s+=
                "TEX normal, fragment.texcoord[0], texture[0], 2D;\n"
                "TEX direction, fragment.texcoord[1], texture[1], CUBE;\n"
                "TEX halfVector, fragment.texcoord[2], texture[2], CUBE;\n"
                "TEX base, fragment.texcoord[3], texture[3], 2D;\n";
            s+=
                "MAD normal.xyz, normal, 2.0, -1.0;\n"
                "MAD direction.xyz, direction, 2.0, -1.0;\n"
                "MAD halfVector.xyz, halfVector, 2.0, -1.0;\n";
            if(!ati&&normalMap) {
                s+="DP3_SAT result.color.rgb, normal, direction;\n"
                   "MOV result.color.a, fragment.color.primary.a;\nEND\n";
                continue;
            }
            if(ati)s+=
                "DP3 amount.x, normal, direction;\nDP3 amount.y, normal, halfVector;\n"
                // InitializeATIFragmentShaders overwrites its first
                // diffuse-color product with dot*secondary in pass two.
                "MUL diffuse.rgb, amount.x, fragment.color.secondary;\n"
                "MUL specular.rgb, fragment.color.secondary, program.local[0];\n";
            else s+=
                "DP3_SAT amount.x, normal, direction;\nDP3_SAT amount.y, normal, halfVector;\n"
                "CMP amount.y, halfVector.z, 0.0, amount.y;\n"
                "MOV_SAT diffuse, program.local[1];\n"
                "MUL_SAT diffuse.rgb, amount.x, diffuse;\n"
                "MUL_SAT diffuse.rgb, diffuse, fragment.color.secondary;\n"
                "MOV_SAT specular, program.local[0];\n"
                "MUL_SAT specular.rgb, specular, fragment.color.secondary;\n";
            s+=
                "MUL amount.y, amount.y, amount.y;\n"
                "MUL amount.y, amount.y, amount.y;\n"
                "MUL amount.y, amount.y, amount.y;\n";
            if(!ati)s+="MUL amount.y, amount.y, amount.y;\n";
            s+=
                "ADD_SAT color.rgb, fragment.color.primary, diffuse;\n"
                "MUL color.rgb, color, base;\n"
                "MUL specular.rgb, specular, amount.y;\n"
                "SUB amount.x, 1.0, base.a;\n"
                "MAD_SAT result.color.rgb, specular, amount.x, color;\n"
                "MOV result.color.a, fragment.color.primary.a;\nEND\n";
        }
        return result;
    }();
    return sources[ati?1:0][normalMap?1:0];
}
}
