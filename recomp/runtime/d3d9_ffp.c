#include "d3d9_internal.h"
#include "gles_extensions.h"
#include "recomp_diag.h"
#include "recomp_profile.h"

#include <android/log.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

enum {
    ATTR_POSITION, ATTR_NORMAL, ATTR_DIFFUSE, ATTR_SPECULAR, ATTR_POINT_SIZE,
    ATTR_UV = 5, ATTR_COUNT = ATTR_UV + D3D_STAGES
};

typedef struct {
    uint16_t coord, transform;
    uint8_t kind, color, alpha, ca[3], aa[3], temp, srgb, address[3];
} StageKey;

typedef struct {
    uint8_t rhw, lighting, normalize, local_viewer, specular, flat, stages;
    uint8_t fog_mode, fog_pixel, fog_range, fog_specular, alpha_compare, clip, srgb;
    uint8_t diffuse, material[4];
    StageKey stage[D3D_STAGES];
} ProgramKey;

typedef struct Program {
    struct Program *next;
    ProgramKey key;
    GLuint handle;
    GLint world, view, projection, normal_mat, eye, light_count;
    GLint viewport, depth, tex_matrices;
    GLint material, ambient, lights, point_size, clip_planes;
    GLint fog, fog_color, factor, constants, borders, bias, alpha_ref;
    uint32_t ep_world, ep_view, ep_proj, ep_texmat;
    uint32_t ep_viewport, ep_material, ep_lights, ep_fog;
    uint32_t ep_rs_misc, ep_clip, ep_tss_const, ep_sampler_misc;
} Program;

struct D3dPrograms { Program *buckets[128], *last; };

typedef struct {
    char text[32768];
    size_t used;
    bool overflow;
} Source;

static void emit(Source *s, const char *fmt, ...) {
    if (s->overflow) return;
    va_list args;
    va_start(args, fmt);
    size_t space = sizeof(s->text) - s->used;
    int count = vsnprintf(s->text + s->used, space, fmt, args);
    va_end(args);
    if (count < 0 || (size_t)count >= space) s->overflow = true;
    else s->used += count;
}

typedef struct {
    unsigned count;
    bool rhw, normal, color, specular;
    D3dElement elements[65];
} VertexLayout;

static const struct { uint8_t count, bytes; GLenum type; bool norm; } element_types[] = {
    {1, 4, GL_FLOAT, false}, {2, 8, GL_FLOAT, false}, {3, 12, GL_FLOAT, false},
    {4, 16, GL_FLOAT, false}, {4, 4, GL_UNSIGNED_BYTE, true}, {4, 4, GL_UNSIGNED_BYTE, false},
    {2, 4, GL_SHORT, false}, {4, 8, GL_SHORT, false}, {4, 4, GL_UNSIGNED_BYTE, true},
    {2, 4, GL_SHORT, true}, {4, 8, GL_SHORT, true}, {2, 4, GL_UNSIGNED_SHORT, true},
    {4, 8, GL_UNSIGNED_SHORT, true}, {4, 4, GL_UNSIGNED_INT_2_10_10_10_REV, false},
    {4, 4, GL_INT_2_10_10_10_REV, true}, {2, 4, GL_HALF_FLOAT, false}, {4, 8, GL_HALF_FLOAT, false}
};

static void fvf_element(VertexLayout *l, unsigned *offset, unsigned type, unsigned usage, unsigned i) {
    l->elements[l->count++] = (D3dElement){ 0, *offset, type, 0, usage, i };
    *offset += element_types[type].bytes;
}

static bool parse_vertex_layout(const D3dState *s, const D3dDeclaration *decl, VertexLayout *l) {
    memset(l, 0, sizeof(*l));
    if (s->declaration) {
        if (!decl) return false;
        l->count = decl->count - 1;
        memcpy(l->elements, decl->elements, l->count * sizeof(l->elements[0]));
    } else {
        uint32_t fvf = s->fvf, pos = fvf & 0x400e;
        unsigned offset = 0;
        if (pos == 2 || (pos >= 6 && pos <= 14)) {
            fvf_element(l, &offset, 2, 0, 0);
            if (pos > 2) offset += (pos - 4) / 2 * 4;
        } else if (pos == 4 || pos == 0x4002) fvf_element(l, &offset, 3, pos == 4 ? 9 : 0, 0);
        else return false;
        if (fvf & 16) fvf_element(l, &offset, 2, 3, 0);
        if (fvf & 32) fvf_element(l, &offset, 0, 4, 0);
        if (fvf & 64) fvf_element(l, &offset, 4, 10, 0);
        if (fvf & 128) fvf_element(l, &offset, 4, 10, 1);
        static const uint8_t uv_type[] = { 1, 2, 3, 0 };
        unsigned count = (fvf >> 8) & 15;
        if (count > D3D_STAGES) return false;
        for (unsigned i = 0; i < count; ++i)
            fvf_element(l, &offset, uv_type[(fvf >> (16 + i * 2)) & 3], 5, i);
    }
    bool position = false;
    for (unsigned i = 0; i < l->count; ++i) {
        const D3dElement *e = &l->elements[i];
        if ((e->usage == 0 || e->usage == 9) && !e->index) {
            l->rhw = e->usage == 9;
            position = true;
        }
        if (e->usage == 3 && !e->index) l->normal = true;
        if (e->usage == 10 && !e->index) l->color = true;
        if (e->usage == 10 && e->index == 1) l->specular = true;
    }
    return position;
}

static const VertexLayout *resolve_vertex_layout(const D3dState *s, const D3dDeclaration *decl,
                                                 VertexLayout *scratch) {
    if (!s->declaration) {
        static struct { uint32_t fvf; bool valid, ok; VertexLayout layout; } cache[16];
        uint32_t fvf = s->fvf;
        unsigned slot = (fvf ^ (fvf >> 5) ^ (fvf >> 10)) & 15u;
        if (__builtin_expect(cache[slot].valid && cache[slot].fvf == fvf, 1))
            return cache[slot].ok ? &cache[slot].layout : NULL;
        cache[slot].fvf = fvf;
        cache[slot].valid = true;
        cache[slot].ok = parse_vertex_layout(s, NULL, &cache[slot].layout);
        return cache[slot].ok ? &cache[slot].layout : NULL;
    }
    return parse_vertex_layout(s, decl, scratch) ? scratch : NULL;
}

static unsigned attr_location(const D3dElement *e) {
    switch (e->usage) {
    case 0: case 9: return e->index == 0 ? ATTR_POSITION : ATTR_COUNT;
    case 3: return e->index == 0 ? ATTR_NORMAL : ATTR_COUNT;
    case 4: return e->index == 0 ? ATTR_POINT_SIZE : ATTR_COUNT;
    case 5: return e->index < D3D_STAGES ? ATTR_UV + e->index : ATTR_COUNT;
    case 10: return e->index < 2 ? ATTR_DIFFUSE + e->index : ATTR_COUNT;
    default: return ATTR_COUNT;
    }
}

static void make_key(const D3dState *s, D3dImage *const bound[D3D_STAGES],
                     const VertexLayout *layout, ProgramKey *k, D3dImage *images[D3D_STAGES]) {
    memset(k, 0, sizeof(*k));
    k->rhw = layout->rhw;
    k->lighting = !layout->rhw && layout->normal && s->rs[137];
    k->normalize = s->rs[143] != 0;
    k->local_viewer = s->rs[142] != 0;
    k->diffuse = layout->color;
    k->specular = s->rs[29] != 0;
    k->flat = s->rs[9] == 1;
    k->clip = k->rhw ? 0 : s->rs[152] & 63;
    k->alpha_compare = s->rs[15] ? s->rs[25] : 0;
    k->srgb = s->rs[194] != 0;
    unsigned states[] = {145, 147, 146, 148};
    for (unsigned i = 0; i < ARRAY_COUNT(states); ++i) {
        unsigned source = s->rs[141] ? s->rs[states[i]] : 0;
        if ((source == 1 && layout->color) || (source == 2 && layout->specular))
            k->material[i] = source;
    }
    if (s->rs[28]) {
        k->fog_pixel = s->rs[35] != 0;
        k->fog_mode = k->fog_pixel ? s->rs[35] : s->rs[140];
        k->fog_specular = !k->fog_pixel && (k->rhw || !k->fog_mode) && layout->specular;
        k->fog_range = s->rs[48] != 0;
    }
    for (unsigned i = 0; i < D3D_STAGES; ++i) {
        const uint32_t *t = s->tss[i], *sampler = s->sampler[i];
        if (t[1] <= 1) break;
        D3dImage *image = s->textures[i] ? bound[i] : NULL;
        if (!image && (t[2] & 15) == 2) break;
        images[i] = image;
        StageKey *stage = &k->stage[k->stages++];
        stage->coord = (t[11] & 7) | ((t[11] >> 8) & 0xf00);
        stage->transform = t[24] & 0x1ff;
        stage->kind = image ? image->type : 0;
        stage->color = t[1];
        stage->alpha = t[4];
        stage->ca[0] = t[26] & 63;
        stage->ca[1] = t[2] & 63;
        stage->ca[2] = t[3] & 63;
        stage->aa[0] = t[27] & 63;
        stage->aa[1] = t[5] & 63;
        stage->aa[2] = t[6] & 63;
        stage->temp = (t[28] & 15) == 5;
        stage->srgb = sampler[11] != 0;
        for (unsigned j = 0; j < 3; ++j)
            stage->address[j] = sampler[j + 1] == 4 || sampler[j + 1] == 5 ? sampler[j + 1] : 0;
    }
}

// v_specular feeds the specular add and D3DTA_SPECULAR arguments; v_fog only
// vertex fog. Each unused varying costs tiler memory traffic per vertex.
static bool uses_specular(const ProgramKey *k) {
    if (k->specular) return true;
    for (unsigned i = 0; i < k->stages; ++i)
        for (unsigned a = 0; a < 3; ++a)
            if ((k->stage[i].ca[a] & 15) == 4 || (k->stage[i].aa[a] & 15) == 4) return true;
    return false;
}

static bool uses_vertex_fog(const ProgramKey *k) {
    return k->fog_specular || (k->fog_mode && !k->fog_pixel);
}

// Colors travel at medium precision; coordinates stay high precision.
static void varying_declarations(Source *s, const ProgramKey *k, const char *direction) {
    const char *flat = k->flat ? "flat " : "";
    emit(s, "%s%s mediump vec4 v_color;\n", flat, direction);
    if (uses_specular(k)) emit(s, "%s%s mediump vec4 v_specular;\n", flat, direction);
    if (uses_vertex_fog(k)) emit(s, "%s mediump float v_fog;\n", direction);
    if (k->clip) emit(s, "%s highp vec4 v_world;\n", direction);
    for (unsigned i = 0; i < k->stages; ++i) emit(s, "%s highp vec4 v_uv%u;\n", direction, i);
}

static const char *fog_fn =
    "highp float fog(highp float z,int mode,highp vec3 p){"
    "if(mode==1)return clamp(exp(-p.z*z),0.0,1.0);"
    "if(mode==2){highp float a=p.z*z;return clamp(exp(-a*a),0.0,1.0);}"
    "if(mode==3)return clamp((p.y-z)/max(p.y-p.x,0.000001),0.0,1.0);return 1.0;}\n";

static void vertex_source(Source *s, const ProgramKey *k) {
    bool need_vn = false;
    for (unsigned i = 0; i < k->stages; ++i) {
        unsigned gen = k->stage[i].coord >> 8;
        if (gen == 1 || gen == 3 || gen == 4) need_vn = true;
    }
    bool need_n = k->lighting || need_vn;
    emit(s, "#version 300 es\nprecision highp float;\n"
         "layout(location=0) in vec4 a_pos;\nlayout(location=1) in vec3 a_normal;\n"
         "layout(location=2) in vec4 a_color;\nlayout(location=3) in vec4 a_spec;\n"
         "layout(location=4) in float a_point;\n");
    for (unsigned i = 0; i < D3D_STAGES; ++i)
        emit(s, "layout(location=%u) in vec4 a_uv%u;\n", ATTR_UV + i, i);
    varying_declarations(s, k, "out");
    emit(s, "uniform mat4 u_world,u_view,u_projection,u_tm[8];\n"
         "uniform mat3 u_normal_mat;\nuniform vec3 u_eye;\nuniform int u_light_count;\n"
         "uniform vec4 u_viewport;\nuniform vec2 u_depth;\nuniform float u_point;\n"
         "uniform vec3 u_fog;\nuniform vec4 u_mat[5],u_ambient,u_lights[56];\n%s", fog_fn);
    emit(s, "void main(){\n"
         "vec4 color=a_color.bgra,spec=a_spec.bgra;\n");
    if (!k->rhw) {
        emit(s, "vec4 wpos=u_world*a_pos, camera=u_view*wpos;\n");
    } else {
        emit(s, "vec4 wpos=a_pos, camera=a_pos;\n");
    }
    if (need_n) emit(s, "vec3 n=u_normal_mat*a_normal;\n");
    if (need_vn) emit(s, "vec3 vn=normalize(mat3(u_view)*n);\n");
    if (k->rhw) {
        emit(s, "float w=1.0/a_pos.w;"
             "vec2 screen=2.0*(a_pos.xy-u_viewport.xy+vec2(0.5))/u_viewport.zw-1.0;"
             "float z=(a_pos.z-u_depth.x)/max(u_depth.y-u_depth.x,0.000001);"
             "gl_Position=vec4(screen*w,(2.0*z-1.0)*w,w);\n");
    } else {
        emit(s, "vec4 p=u_projection*camera;"
             "gl_Position=vec4(p.x+p.w/u_viewport.z,-p.y+p.w/u_viewport.w,2.0*p.z-p.w,p.w);\n");
    }
    if (k->clip) emit(s, "v_world=wpos;\n");
    emit(s, "gl_PointSize=a_point>0.0?a_point:u_point;\n");
    if (k->lighting) {
        static const char *const components[] = {"md", "ma", "ms", "me"};
        for (unsigned i = 0; i < ARRAY_COUNT(components); ++i) {
            unsigned source = k->material[i];
            if (source) emit(s, "vec4 %s=%s;\n", components[i], source == 1 ? "color" : "spec");
            else emit(s, "vec4 %s=u_mat[%u];\n", components[i], i);
        }
        if (k->normalize) emit(s, "n=normalize(n);\n");
        emit(s, "vec3 lit=me.rgb+ma.rgb*u_ambient.rgb,highlights=vec3(0.0);\n");
        if (k->specular) {
            emit(s, "vec3 viewer=normalize(%s);\n",
                 k->local_viewer ? "u_eye-wpos.xyz" : "-u_view[2].xyz");
        }
        emit(s, "for(int i=0;i<u_light_count;++i){int o=i*7; vec4 lp=u_lights[o+3];"
             "int type=int(lp.w);"
             "vec4 ld=u_lights[o+4],att=u_lights[o+5],spot=u_lights[o+6];"
             "vec3 delta=lp.xyz-wpos.xyz; float dist=length(delta);"
             "vec3 l=type==3?normalize(-ld.xyz):delta/max(dist,0.000001);"
             "float a=1.0;"
             "if(type!=3){if(dist>ld.w)continue;"
             "a=1.0/max(dot(att.xyz,vec3(1.0,dist,dist*dist)),0.000001);}"
             "if(type==2){float c=dot(-l,normalize(ld.xyz));"
             "a*=pow(clamp((c-spot.y)/max(spot.x-spot.y,0.000001),0.0,1.0),max(att.w,0.000001));}"
             "float ndl=max(dot(n,l),0.0);"
             "lit+=a*(ma.rgb*u_lights[o+2].rgb+ndl*md.rgb*u_lights[o].rgb);\n");
        if (k->specular) {
            emit(s, "if(ndl>0.0){"
                 "float h=max(dot(n,normalize(l+viewer)),0.0);"
                 "highlights+=a*pow(h,max(u_mat[4].x,0.000001))*ms.rgb*u_lights[o+1].rgb;}\n");
        }
        emit(s, "}v_color=clamp(vec4(lit,md.a),0.0,1.0);\n");
        if (uses_specular(k)) emit(s, "v_specular=vec4(clamp(highlights,0.0,1.0),spec.a);\n");
    } else {
        emit(s, "v_color=color;\n");
        if (uses_specular(k)) emit(s, "v_specular=spec;\n");
    }
    if (k->fog_specular) emit(s, "v_fog=spec.a;\n");
    else if (k->fog_mode && !k->fog_pixel)
        emit(s, "v_fog=fog(%s,%u,u_fog);\n", k->fog_range ? "length(camera.xyz)" : "abs(camera.z)",
             k->fog_mode);

    for (unsigned i = 0; i < k->stages; ++i) {
        unsigned coord = k->stage[i].coord;
        switch (coord >> 8) {
        case 1: emit(s, "v_uv%u=vec4(vn,1.0);\n", i); break;
        case 2: emit(s, "v_uv%u=camera;\n", i); break;
        case 3: emit(s, "v_uv%u=vec4(reflect(normalize(camera.xyz),vn),1.0);\n", i); break;
        case 4:
            emit(s, "{vec3 r=reflect(normalize(camera.xyz),vn);"
                 "v_uv%u=vec4(r.xy/max(2.0*length(r+vec3(0,0,1)),0.000001)+0.5,0.0,1.0);}\n", i);
            break;
        default: emit(s, "v_uv%u=a_uv%u;\n", i, coord & 7); break;
        }
        if (k->stage[i].transform & 0xff) emit(s, "v_uv%u=u_tm[%u]*v_uv%u;\n", i, i, i);
    }
    emit(s, "}\n");
}

static const char *combine_fn =
    "vec4 combine(int op,vec4 a,vec4 b,vec4 c,vec4 cur,vec4 tx){\n"
    "switch(op){"
    "case 2:return a;case 3:return b;case 4:return a*b;"
    "case 5:return 2.0*a*b;case 6:return 4.0*a*b;"
    "case 7:return a+b;case 8:return a+b-0.5;case 9:return 2.0*(a+b-0.5);"
    "case 10:return a-b;case 11:return a+b-a*b;"
    "case 12:return mix(b,a,v_color.a);case 13:return mix(b,a,tx.a);"
    "case 14:return mix(b,a,u_factor.a);case 15:return a+b*(1.0-tx.a);"
    "case 16:return mix(b,a,cur.a);case 17:return a*b;"
    "case 18:return a+a.a*b;case 19:return a*b+a.a;"
    "case 20:return a+(1.0-a.a)*b;case 21:return (1.0-a)*b+a.a;"
    "case 24:return vec4(dot(2.0*a.rgb-1.0,2.0*b.rgb-1.0));"
    "case 25:return c+a*b;case 26:return mix(b,a,c);default:return cur;}}\n";

static void shader_arg(char out[80], unsigned arg, unsigned stage) {
    static const char *const sources[] = {
        "v_color", "current", "texel", "u_factor", "v_specular", "temp", NULL
    };
    unsigned index = arg & 15;
    char constant[32];
    snprintf(constant, sizeof(constant), "u_const[%u]", stage);
    const char *src = index == 6 ? constant : index < 6 ? sources[index] : "current";
    snprintf(out, 80, "%s%s%s%s%s", arg & 16 ? "(vec4(1.0)-" : "",
             arg & 32 ? "vec4(" : "", src, arg & 32 ? ".a)" : "", arg & 16 ? ")" : "");
}

static void fragment_source(Source *s, const ProgramKey *k) {
    // 8-bit color math is exact enough at medium precision, which Mali and
    // Adreno run at twice the rate. Coordinates, clip planes and fog stay high.
    emit(s, "#version 300 es\nprecision mediump float;\nprecision mediump int;\n");
    varying_declarations(s, k, "in");
    emit(s, "layout(location=0) out vec4 frag;\n"
         "uniform vec4 u_factor,u_const[8],u_fog_color,u_borders[8];\n"
         "uniform highp vec4 u_clip[6];\nuniform highp vec3 u_fog;\n"
         "uniform int u_alpha_ref;\nuniform float u_bias[8];\n");
    for (unsigned i = 0; i < k->stages; ++i) {
        unsigned kind = k->stage[i].kind;
        if (kind) emit(s, "uniform mediump %s u_tex%u;\n",
                       kind == 5 ? "samplerCube" : kind == 4 ? "sampler3D" : "sampler2D", i);
    }
    emit(s, "%s%svoid main(){\nvec4 current=v_color,temp=vec4(0.0);\n",
         k->fog_pixel ? fog_fn : "", combine_fn);
    for (unsigned c = 0; c < 6; ++c)
        if (k->clip & (1 << c)) emit(s, "if(dot(v_world,u_clip[%u])<0.0)discard;\n", c);
    for (unsigned i = 0; i < k->stages; ++i) {
        const StageKey *t = &k->stage[i];
        char args[6][80];
        for (unsigned a = 0; a < 3; ++a) {
            shader_arg(args[a], t->ca[a], i);
            shader_arg(args[a + 3], t->aa[a], i);
        }
        emit(s, "{\n");
        if (t->kind) {
            emit(s, "highp vec4 uv=v_uv%u;\n", i);
            unsigned dims = t->transform & 0xff;
            if ((t->transform & 0x100) && dims >= 2 && dims <= 4)
                emit(s, "uv/=(abs(uv[%u])>0.000001?uv[%u]:0.000001);\n", dims - 1, dims - 1);
            if (t->kind != 5)
                for (unsigned j = 0; j < (t->kind == 4 ? 3u : 2u); ++j)
                    if (t->address[j] == 5) emit(s, "uv[%u]=abs(uv[%u]);\n", j, j);
            emit(s, "vec4 texel=texture(u_tex%u,uv.%s,u_bias[%u]);\n",
                 i, t->kind == 3 ? "xy" : "xyz", i);
            if (t->kind != 5)
                for (unsigned j = 0; j < (t->kind == 4 ? 3u : 2u); ++j)
                    if (t->address[j] == 4)
                        emit(s, "if(uv[%u]<0.0||uv[%u]>1.0)texel=u_borders[%u];\n", j, j, i);
            if (t->srgb) emit(s, "texel.rgb=mix(texel.rgb/12.92,pow((texel.rgb+0.055)/1.055,vec3(2.4)),"
                                 "step(vec3(0.04045),texel.rgb));\n");
        } else emit(s, "vec4 texel=vec4(1.0);\n");
        emit(s, "vec3 rgb=combine(%u,%s,%s,%s,current,texel).rgb;\n",
             t->color, args[1], args[2], args[0]);
        if (t->color == 24) emit(s, "float a=rgb.r;\n");
        else emit(s, "float a=combine(%u,%s,%s,%s,current,texel).a;\n",
                  t->alpha, args[4], args[5], args[3]);
        emit(s, "%s=clamp(vec4(rgb,a),0.0,1.0);}\n", t->temp ? "temp" : "current");
    }
    if (k->alpha_compare == 1) emit(s, "discard;\n");
    else if (k->alpha_compare >= 2 && k->alpha_compare <= 7) {
        static const char *const op[] = {">=", "!=", ">", "<=", "==", "<"};
        emit(s, "if(int(current.a*255.0+0.5)%su_alpha_ref)discard;\n", op[k->alpha_compare - 2]);
    }
    if (k->specular) emit(s, "current.rgb=clamp(current.rgb+v_specular.rgb,0.0,1.0);\n");
    if (k->fog_pixel) emit(s, "current.rgb=mix(u_fog_color.rgb,current.rgb,"
                           "fog(gl_FragCoord.z,%u,u_fog));\n", k->fog_mode);
    else if (k->fog_specular || k->fog_mode)
        emit(s, "current.rgb=mix(u_fog_color.rgb,current.rgb,v_fog);\n");
    if (k->srgb) emit(s, "current.rgb=mix(current.rgb*12.92,1.055*pow(current.rgb,vec3(1.0/2.4))-0.055,"
                        "step(vec3(0.0031308),current.rgb));\n");
    emit(s, "frag=current;}\n");
}

static GLuint compile(GLenum type, const char *text) {
    GLuint shader = glCreateShader(type);
    const GLchar *source = text;
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok) return shader;
    char log[1024];
    glGetShaderInfoLog(shader, sizeof(log), NULL, log);
    recomp_android_log(ANDROID_LOG_ERROR, "recomp", "GLSL compile: %s", log);
    glDeleteShader(shader);
    return 0;
}

GLuint d3d_link_program(const char *vertex, const char *fragment) {
    recomp_diag_note(DIAG_WORK_SHADER, 1);
    GLuint vs = compile(GL_VERTEX_SHADER, vertex);
    GLuint ps = compile(GL_FRAGMENT_SHADER, fragment);
    GLuint program = 0;
    if (vs && ps) {
        program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, ps);
        glLinkProgram(program);
        GLint ok;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[1024];
            glGetProgramInfoLog(program, sizeof(log), NULL, log);
            recomp_android_log(ANDROID_LOG_ERROR, "recomp", "GLSL link: %s", log);
            glDeleteProgram(program);
            program = 0;
        }
    }
    if (vs) glDeleteShader(vs);
    if (ps) glDeleteShader(ps);
    return program;
}

// Programs used in earlier sessions, saved under the app cache and built at the
// first draw of the next one (the boot screen), so a battle does not pause to
// compile the shader for an effect seen before. With ANGLE's blob cache or
// Android's own shader cache, that build mostly loads a stored binary.
enum { WARM_MAX = 256, WARM_VERSION = 1 };
static pthread_mutex_t warm_lock = PTHREAD_MUTEX_INITIALIZER;
static ProgramKey warm_keys[WARM_MAX];
static unsigned warm_count;
static bool warm_loaded, warm_save_pending;

typedef struct {
    char magic[4];
    uint32_t version, key_size, stages, count;
    uint64_t checksum;
} WarmHeader;

static uint64_t warm_checksum(const void *data, size_t size) {
    uint64_t hash = 0xcbf29ce484222325ull;
    const uint8_t *p = data;
    for (size_t i = 0; i < size; ++i) hash = (hash ^ p[i]) * 0x100000001b3ull;
    return hash;
}

static bool warm_path(char *out, size_t size, const char *suffix) {
#ifdef RECOMP_PACKAGED_GPU
    const char *dir = gles_provider_cache_dir();
    return dir && dir[0] && snprintf(out, size, "%s/ffp-programs.bin%s", dir, suffix) < (int)size;
#else
    (void)out; (void)size; (void)suffix;
    return false;
#endif
}

// Called with warm_lock held.
static void warm_load(void) {
    warm_loaded = true;
    char path[512];
    if (!warm_path(path, sizeof(path), "")) return;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    WarmHeader h;
    static ProgramKey keys[WARM_MAX];
    if (read(fd, &h, sizeof(h)) == (ssize_t)sizeof(h) && !memcmp(h.magic, "BRFP", 4) &&
        h.version == WARM_VERSION && h.key_size == sizeof(ProgramKey) &&
        h.stages == D3D_STAGES && h.count <= WARM_MAX) {
        size_t bytes = h.count * sizeof(ProgramKey);
        if (read(fd, keys, bytes) == (ssize_t)bytes && warm_checksum(keys, bytes) == h.checksum) {
            for (unsigned i = 0; i < h.count; ++i)
                if (keys[i].stages <= D3D_STAGES) warm_keys[warm_count++] = keys[i];
        }
    }
    close(fd);
}

void recomp_cpu_allow_all(void);

static void *warm_save(void *unused) {
    recomp_cpu_allow_all();   // not on the big cores the render threads are pinned to
    (void)unused;
    sleep(2);  // gather the programs a new scene builds together
    static ProgramKey keys[WARM_MAX];
    pthread_mutex_lock(&warm_lock);
    unsigned count = warm_count;
    memcpy(keys, warm_keys, count * sizeof(ProgramKey));
    warm_save_pending = false;
    pthread_mutex_unlock(&warm_lock);
    char path[512], temp[520];
    if (!warm_path(path, sizeof(path), "") || !warm_path(temp, sizeof(temp), ".tmp")) return NULL;
    WarmHeader h = { {'B', 'R', 'F', 'P'}, WARM_VERSION, sizeof(ProgramKey), D3D_STAGES, count,
                     warm_checksum(keys, count * sizeof(ProgramKey)) };
    int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return NULL;
    bool ok = write(fd, &h, sizeof(h)) == (ssize_t)sizeof(h) &&
              write(fd, keys, count * sizeof(ProgramKey)) == (ssize_t)(count * sizeof(ProgramKey));
    ok = fsync(fd) == 0 && ok;
    if (close(fd) != 0) ok = false;
    if (!ok || rename(temp, path) != 0) unlink(temp);
    return NULL;
}

static void warm_record(const ProgramKey *k) {
    pthread_mutex_lock(&warm_lock);
    if (!warm_loaded) warm_load();
    // Same comparison as find_program: disabled stages don't affect GLSL.
    size_t size = offsetof(ProgramKey, stage) + k->stages * sizeof(k->stage[0]);
    for (unsigned i = 0; i < warm_count; ++i)
        if (warm_keys[i].stages == k->stages && !memcmp(&warm_keys[i], k, size)) {
            pthread_mutex_unlock(&warm_lock);
            return;
        }
    if (warm_count < WARM_MAX) {
        warm_keys[warm_count++] = *k;
        if (!warm_save_pending) {
            pthread_t thread;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            warm_save_pending = pthread_create(&thread, &attr, warm_save, NULL) == 0;
            pthread_attr_destroy(&attr);
        }
    }
    pthread_mutex_unlock(&warm_lock);
}

static Program *find_program(D3dDevice *dev, const ProgramKey *k);

static void warm_programs(D3dDevice *dev) {
    static ProgramKey keys[WARM_MAX];
    pthread_mutex_lock(&warm_lock);
    if (!warm_loaded) warm_load();
    unsigned count = warm_count;
    memcpy(keys, warm_keys, count * sizeof(ProgramKey));
    pthread_mutex_unlock(&warm_lock);
    for (unsigned i = 0; i < count; ++i) find_program(dev, &keys[i]);
    if (count) recomp_android_log(ANDROID_LOG_INFO, "recomp", "Prebuilt %u shader programs", count);
}

static uint32_t hash_key(const ProgramKey *k, size_t size) {
    uint32_t hash = 2166136261u;
    const uint8_t *bytes = (const uint8_t *)k;
    for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 16777619u;
    return hash;
}

static Program *find_program(D3dDevice *dev, const ProgramKey *k) {
    if (!dev->programs) {
        dev->programs = calloc(1, sizeof(*dev->programs));
        if (!dev->programs) return NULL;
        warm_programs(dev);
    }
    // The header includes the stage count. Disabled stages don't affect GLSL.
    size_t size = offsetof(ProgramKey, stage) + k->stages * sizeof(k->stage[0]);
    Program *last = dev->programs->last;
    if (last && !memcmp(&last->key, k, size)) return last;
    uint32_t hash = hash_key(k, size);
    Program **head = &dev->programs->buckets[hash % ARRAY_COUNT(dev->programs->buckets)];
    for (Program *p = *head; p; p = p->next) {
        if (!memcmp(&p->key, k, size)) {
            dev->programs->last = p;
            return p;
        }
    }
    Source vs = {0}, fs = {0};
    vertex_source(&vs, k);
    fragment_source(&fs, k);
    if (vs.overflow || fs.overflow) return NULL;
    Program *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->handle = d3d_link_program(vs.text, fs.text);
    if (p->handle) {
        glUseProgram(p->handle);
        dev->gl_program = p->handle;
#define LOCATION(field, name) p->field = glGetUniformLocation(p->handle, name)
        LOCATION(world, "u_world"); LOCATION(view, "u_view"); LOCATION(projection, "u_projection");
        LOCATION(normal_mat, "u_normal_mat"); LOCATION(eye, "u_eye"); LOCATION(light_count, "u_light_count");
        LOCATION(viewport, "u_viewport"); LOCATION(depth, "u_depth"); LOCATION(tex_matrices, "u_tm[0]");
        LOCATION(material, "u_mat[0]"); LOCATION(ambient, "u_ambient"); LOCATION(lights, "u_lights[0]");
        LOCATION(point_size, "u_point"); LOCATION(clip_planes, "u_clip[0]");
        LOCATION(fog, "u_fog"); LOCATION(fog_color, "u_fog_color"); LOCATION(factor, "u_factor");
        LOCATION(constants, "u_const[0]"); LOCATION(borders, "u_borders[0]");
        LOCATION(bias, "u_bias[0]"); LOCATION(alpha_ref, "u_alpha_ref");
#undef LOCATION
        for (unsigned i = 0; i < k->stages; ++i) {
            char name[16];
            snprintf(name, sizeof(name), "u_tex%u", i);
            glUniform1i(glGetUniformLocation(p->handle, name), i);
        }
    }
    memcpy(&p->key, k, sizeof(*k));
    if (p->handle) warm_record(k);
    p->next = *head;
    *head = p;
    dev->programs->last = p;
    return p;
}

static float float_state(uint32_t bits) {
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

static void compute_normal_mat3(const float m[16], float out[9]) {
    // m is column-major for GLSL mat3(u_world): columns are m[0..2], m[4..6], m[8..10].
    // transpose(inverse(A)) = cofactor(A) / det(A).
    float c00 = m[5] * m[10] - m[6] * m[9];
    float c01 = m[6] * m[8]  - m[4] * m[10];
    float c02 = m[4] * m[9]  - m[5] * m[8];
    float c10 = m[9] * m[2]  - m[10] * m[1];
    float c11 = m[10] * m[0] - m[8] * m[2];
    float c12 = m[8] * m[1]  - m[9] * m[0];
    float c20 = m[1] * m[6]  - m[2] * m[5];
    float c21 = m[2] * m[4]  - m[0] * m[6];
    float c22 = m[0] * m[5]  - m[1] * m[4];
    float det = m[0] * c00 + m[1] * c01 + m[2] * c02;
    if (fabsf(det) > 1e-12f) {
        float inv = 1.0f / det;
        out[0] = c00 * inv; out[1] = c01 * inv; out[2] = c02 * inv;
        out[3] = c10 * inv; out[4] = c11 * inv; out[5] = c12 * inv;
        out[6] = c20 * inv; out[7] = c21 * inv; out[8] = c22 * inv;
    } else {
        out[0] = m[0]; out[1] = m[1]; out[2] = m[2];
        out[3] = m[4]; out[4] = m[5]; out[5] = m[6];
        out[6] = m[8]; out[7] = m[9]; out[8] = m[10];
    }
}

static void compute_eye_pos(const float v[16], float eye[3]) {
    float inv_t[9];
    compute_normal_mat3(v, inv_t);
    // Rows of R^-1 are the columns of inv_t = cofactor(R)/det(R).
    float tx = v[12], ty = v[13], tz = v[14];
    eye[0] = -(inv_t[0] * tx + inv_t[1] * ty + inv_t[2] * tz);
    eye[1] = -(inv_t[3] * tx + inv_t[4] * ty + inv_t[5] * tz);
    eye[2] = -(inv_t[6] * tx + inv_t[7] * ty + inv_t[8] * tz);
}

static void program_state(D3dDevice *dev, Program *p) {
    const D3dState *s = &dev->rstate;
    const D3dEpochs *ep = &dev->rep;
    if (dev->gl_program != p->handle) {
        glUseProgram(p->handle);
        dev->gl_program = p->handle;
    }
    // D3D stores row-major row-vector matrices. Uploading those bytes as
    // column-major gives their transposes, so GLSL uses P*(V*(W*p)).
    if (p->ep_world != ep->world) {
        if (p->world >= 0) glUniformMatrix4fv(p->world, 1, GL_FALSE, s->transforms[256]);
        if (p->normal_mat >= 0) {
            if (dev->cached_normal_ep != ep->world) {
                compute_normal_mat3(s->transforms[256], dev->cached_normal_mat);
                dev->cached_normal_ep = ep->world;
            }
            glUniformMatrix3fv(p->normal_mat, 1, GL_FALSE, dev->cached_normal_mat);
        }
        p->ep_world = ep->world;
    }
    if (p->ep_view != ep->view) {
        if (p->view >= 0) glUniformMatrix4fv(p->view, 1, GL_FALSE, s->transforms[2]);
        if (p->eye >= 0) {
            if (dev->cached_eye_ep != ep->view) {
                compute_eye_pos(s->transforms[2], dev->cached_eye);
                dev->cached_eye_ep = ep->view;
            }
            glUniform3fv(p->eye, 1, dev->cached_eye);
        }
        p->ep_view = ep->view;
    }
    if (p->ep_proj != ep->proj) {
        if (p->projection >= 0) glUniformMatrix4fv(p->projection, 1, GL_FALSE, s->transforms[3]);
        p->ep_proj = ep->proj;
    }
    if (p->ep_texmat != ep->texmat) {
        if (p->tex_matrices >= 0 && p->key.stages > 0)
            glUniformMatrix4fv(p->tex_matrices, p->key.stages, GL_FALSE, s->transforms[16]);
        p->ep_texmat = ep->texmat;
    }
    if (p->ep_viewport != ep->viewport) {
        const D3dViewport *v = &s->viewport;
        if (p->viewport >= 0) glUniform4f(p->viewport, v->x, v->y, v->width, v->height);
        if (p->depth >= 0) glUniform2f(p->depth, v->min_z, v->max_z);
        p->ep_viewport = ep->viewport;
    }
    if (p->ep_rs_misc != ep->rs_misc) {
        float color[4];
        if (p->point_size >= 0) glUniform1f(p->point_size, fmaxf(float_state(s->rs[154]), 1));
        if (p->alpha_ref >= 0) glUniform1i(p->alpha_ref, s->rs[24] & 255);
        if (p->factor >= 0)    { d3d_argb(s->rs[60], color); glUniform4fv(p->factor, 1, color); }
        if (p->ambient >= 0)   { d3d_argb(s->rs[139], color); glUniform4fv(p->ambient, 1, color); }
        p->ep_rs_misc = ep->rs_misc;
    }
    if (p->ep_fog != ep->fog) {
        if (p->fog >= 0) glUniform3f(p->fog, float_state(s->rs[36]), float_state(s->rs[37]), float_state(s->rs[38]));
        if (p->fog_color >= 0) {
            float color[4];
            d3d_argb(s->rs[34], color);
            glUniform4fv(p->fog_color, 1, color);
        }
        p->ep_fog = ep->fog;
    }
    if (p->ep_clip != ep->clip) {
        if (p->clip_planes >= 0) glUniform4fv(p->clip_planes, 6, s->clip[0]);
        p->ep_clip = ep->clip;
    }
    if (p->ep_material != ep->material) {
        if (p->material >= 0) {
            float material[5][4] = {{0}};
            memcpy(material, &s->material, sizeof(s->material));
            glUniform4fv(p->material, 5, material[0]);
        }
        p->ep_material = ep->material;
    }
    if (p->ep_lights != ep->lights) {
        if (p->lights >= 0 || p->light_count >= 0) {
            if (dev->cached_lights_ep != ep->lights) {
                int active = 0;
                for (unsigned i = 0; i < D3D_LIGHTS; ++i) {
                    if (!s->light_enabled[i]) continue;
                    const D3dLight *l = &s->lights[i];
                    if (l->type == 0) continue;
                    memset(dev->cached_lights[active], 0, sizeof(dev->cached_lights[active]));
                    memcpy(dev->cached_lights[active][0], l->diffuse, 16);
                    memcpy(dev->cached_lights[active][1], l->specular, 16);
                    memcpy(dev->cached_lights[active][2], l->ambient, 16);
                    memcpy(dev->cached_lights[active][3], l->position, 12);
                    memcpy(dev->cached_lights[active][4], l->direction, 12);
                    memcpy(dev->cached_lights[active][5], l->attenuation, 12);
                    dev->cached_lights[active][3][3] = (float)l->type;
                    dev->cached_lights[active][4][3] = l->range;
                    dev->cached_lights[active][5][3] = l->falloff;
                    if (l->type == 2) {
                        dev->cached_lights[active][6][0] = cosf(l->theta * 0.5f);
                        dev->cached_lights[active][6][1] = cosf(l->phi * 0.5f);
                    }
                    ++active;
                }
                dev->cached_light_count = active;
                dev->cached_lights_ep = ep->lights;
            }
            if (p->light_count >= 0) glUniform1i(p->light_count, dev->cached_light_count);
            if (p->lights >= 0 && dev->cached_light_count > 0)
                glUniform4fv(p->lights, dev->cached_light_count * 7, dev->cached_lights[0][0]);
        }
        p->ep_lights = ep->lights;
    }
    if (p->ep_tss_const != ep->tss_const) {
        if (p->constants >= 0 && p->key.stages > 0) {
            float constants[D3D_STAGES][4];
            for (unsigned i = 0; i < p->key.stages; ++i) d3d_argb(s->tss[i][32], constants[i]);
            glUniform4fv(p->constants, p->key.stages, constants[0]);
        }
        p->ep_tss_const = ep->tss_const;
    }
    if (p->ep_sampler_misc != ep->sampler_misc) {
        if (p->borders >= 0 && p->key.stages > 0) {
            float borders[D3D_STAGES][4];
            for (unsigned i = 0; i < p->key.stages; ++i) d3d_argb(s->sampler[i][4], borders[i]);
            glUniform4fv(p->borders, p->key.stages, borders[0]);
        }
        if (p->bias >= 0 && p->key.stages > 0) {
            float bias[D3D_STAGES];
            for (unsigned i = 0; i < p->key.stages; ++i) bias[i] = float_state(s->sampler[i][8]);
            glUniform1fv(p->bias, p->key.stages, bias);
        }
        p->ep_sampler_misc = ep->sampler_misc;
    }
}

static GLenum address_mode(unsigned d3d) {
    return d3d == 1 ? GL_REPEAT : d3d == 2 ? GL_MIRRORED_REPEAT : GL_CLAMP_TO_EDGE;
}

static bool bind_textures(D3dDevice *dev, const ProgramKey *key, D3dSurface *target,
                          D3dImage *const images[D3D_STAGES]) {
    const D3dState *s = &dev->rstate;
    unsigned last_active = 0;
    for (unsigned i = 0; i < key->stages; ++i) {
        D3dImage *image = images[i];
        if (!image) continue;
        if (image == target->image) return false;
        // Texel data arrives in upload commands ahead of the draw.
        bool need_upload = !image->name || image->uploaded_lod != image->r_lod;
        if (need_upload || dev->gl_tex[i] != image->name) {
            if (last_active != i) { glActiveTexture(GL_TEXTURE0 + i); last_active = i; }
            if (need_upload) {
                if (!d3d_prepare_image(image)) return false;
            } else {
                glBindTexture(image->target, image->name);
            }
            dev->gl_tex[i] = image->name;
        }
        const uint32_t *sampler = s->sampler[i];
        bool has_mips = image->levels > 1;
        uint64_t skey = (1ull << 63)
            | ((uint64_t)(sampler[1] & 7u))
            | ((uint64_t)(sampler[2] & 7u) << 3)
            | ((uint64_t)(sampler[3] & 7u) << 6)
            | ((uint64_t)(sampler[5] > 1) << 9)
            | ((uint64_t)(sampler[6] > 1) << 10)
            | ((uint64_t)(has_mips ? (sampler[7] & 3u) : 0u) << 11)
            | ((uint64_t)(sampler[9] & 255u) << 13);
        if (dev->gl_sampler_key[i] != skey || !dev->gl_cache_valid) {
            GLuint id = dev->samplers[i];
            glBindSampler(i, id);
            if (dev->gl_sampler_key[i] != skey) {
                glSamplerParameteri(id, GL_TEXTURE_WRAP_S, address_mode(sampler[1]));
                glSamplerParameteri(id, GL_TEXTURE_WRAP_T, address_mode(sampler[2]));
                glSamplerParameteri(id, GL_TEXTURE_WRAP_R, address_mode(sampler[3]));
                bool linear = sampler[6] > 1;
                GLenum min_filter = linear ? GL_LINEAR : GL_NEAREST;
                if (has_mips && sampler[7] == 1)
                    min_filter = linear ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST;
                if (has_mips && sampler[7] == 2)
                    min_filter = linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR;
                glSamplerParameteri(id, GL_TEXTURE_MIN_FILTER, min_filter);
                glSamplerParameteri(id, GL_TEXTURE_MAG_FILTER, sampler[5] > 1 ? GL_LINEAR : GL_NEAREST);
                glSamplerParameterf(id, GL_TEXTURE_MIN_LOD, (float)sampler[9]);
                dev->gl_sampler_key[i] = skey;
            }
        }
    }
    if (last_active != 0) glActiveTexture(GL_TEXTURE0);
    return true;
}

static GLenum compare(unsigned i) {
    return i >= 1 && i <= 8 ? GL_NEVER + i - 1 : GL_ALWAYS;
}

static GLenum blend(unsigned i, GLenum fallback) {
    static const GLenum values[] = {
        0, GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA,
        GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR,
        GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA_SATURATE, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
        GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR
    };
    return i > 0 && i < ARRAY_COUNT(values) ? values[i] : fallback;
}

static GLenum blend_op(unsigned i) {
    static const GLenum values[] = {GL_FUNC_ADD, GL_FUNC_ADD, GL_FUNC_SUBTRACT,
                                    GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX};
    return i < ARRAY_COUNT(values) ? values[i] : GL_FUNC_ADD;
}

static GLenum stencil_op(unsigned i) {
    static const GLenum values[] = {GL_KEEP, GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR,
                                    GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
    return i < ARRAY_COUNT(values) ? values[i] : GL_KEEP;
}

static void capability(GLenum cap, bool enabled) {
    if (enabled) glEnable(cap);
    else glDisable(cap);
}

// Applies only the GL state that differs from what this function last set.
// Heavy scenes alternate blend, depth and stencil settings between hundreds
// of draws; re-sending all ~20 calls for any change cost ANGLE validation and
// pipeline lookups on every one. Code that changes GL state elsewhere clears
// gl_raster_valid (d3d_invalidate_gl_cache), which re-applies everything.
static void raster_state(D3dDevice *dev, bool depth_buffer, bool has_alpha) {
    if (__builtin_expect(dev->gl_raster_valid && dev->gl_raster_serial == dev->gl_state_serial &&
                         dev->gl_depth_buf == depth_buffer && dev->gl_has_alpha == has_alpha, 1))
        return;
    const D3dState *s = &dev->rstate;
    const uint32_t *r = s->rs;
    const D3dViewport *v = &s->viewport;
    enum { ZENABLE, ZWRITE, SRCBLEND, DSTBLEND, CULL, ZFUNC, DITHER, BLEND,
           STENCIL, SFAIL, SZFAIL, SPASS, SFUNC, SREF, SMASK, SWMASK,
           COLORWRITE, BLENDOP, SCISSOR, SLOPEBIAS, TWOSIDED, BLENDFACTOR, DEPTHBIAS, SEPALPHA,
           CCW_SFAIL, CCW_SZFAIL, CCW_SPASS, CCW_SFUNC, SNAP_WORDS };
    uint32_t snap[SNAP_WORDS] = {
        r[7], r[14], r[19], r[20], r[22], r[23], r[26], r[27],
        r[52], r[53], r[54], r[55], r[56], r[57], r[58], r[59],
        r[168], r[171], r[174], r[175], r[185], r[193], r[195],
        (r[206] ? ((r[207] & 255u) | ((r[208] & 255u) << 8) | ((r[209] & 255u) << 16) | 0x80000000u) : 0u),
        r[186], r[187], r[188], r[189]
    };
    _Static_assert(sizeof(snap) == sizeof(dev->gl_rs_cached), "raster snapshot size");
    const uint32_t *o = dev->gl_rs_cached;
    bool all = !dev->gl_raster_valid;
    bool viewport_changed = all || memcmp(&dev->gl_viewport, v, sizeof(*v)) != 0;
    bool scissor_changed = all || memcmp(&dev->gl_scissor, &s->scissor, sizeof(s->scissor)) != 0;
    if (!all && !viewport_changed && dev->gl_depth_buf == depth_buffer &&
        dev->gl_has_alpha == has_alpha && (!r[174] || !scissor_changed) &&
        memcmp(o, snap, sizeof(snap)) == 0) {
        dev->gl_raster_serial = dev->gl_state_serial;
        return;
    }
#define CHANGED(i) (all || o[i] != snap[i])
    if (viewport_changed) {
        glViewport(v->x, v->y, v->width, v->height);
        glDepthRangef(v->min_z, v->max_z);
    }
    if (CHANGED(SCISSOR)) capability(GL_SCISSOR_TEST, r[174] != 0);
    if (r[174] && (CHANGED(SCISSOR) || scissor_changed)) {
        const D3dRect *b = &s->scissor;
        glScissor(b->left, b->top, b->right > b->left ? b->right - b->left : 0,
                  b->bottom > b->top ? b->bottom - b->top : 0);
    }
    bool depth_test = depth_buffer && r[7];
    if (all || depth_test != (dev->gl_depth_buf && o[ZENABLE])) capability(GL_DEPTH_TEST, depth_test);
    if (CHANGED(ZWRITE)) glDepthMask(r[14] != 0);
    if (CHANGED(ZFUNC)) glDepthFunc(compare(r[23]));
    // Guest Y grows down; row zero is GL row zero until Present flips it.
    // A clockwise screen-space D3D triangle is therefore GL front-facing.
    if (all) glFrontFace(GL_CCW);
    if (CHANGED(CULL)) {
        capability(GL_CULL_FACE, r[22] == 2 || r[22] == 3);
        glCullFace(r[22] == 2 ? GL_FRONT : GL_BACK);
    }
    if (CHANGED(COLORWRITE) || dev->gl_has_alpha != has_alpha)
        glColorMask(r[168] & 1, (r[168] & 2) != 0, (r[168] & 4) != 0, has_alpha && (r[168] & 8));
    if (CHANGED(DITHER)) capability(GL_DITHER, r[26] != 0);
    if (CHANGED(BLEND)) capability(GL_BLEND, r[27] != 0);
    if (r[27]) {
        // Blend parameters are only sent while blending is on, so compare
        // against the cache only if it was on for the previous draw too.
        bool fresh = all || !o[BLEND];
        if (fresh || o[SRCBLEND] != snap[SRCBLEND] || o[DSTBLEND] != snap[DSTBLEND] ||
            o[SEPALPHA] != snap[SEPALPHA]) {
            GLenum src = blend(r[19], GL_ONE), dst = blend(r[20], GL_ZERO);
            if (r[19] == 12) dst = GL_ONE_MINUS_SRC_ALPHA;
            if (r[19] == 13) dst = GL_SRC_ALPHA;
            GLenum sa = r[206] ? blend(r[207], GL_ONE) : src;
            GLenum da = r[206] ? blend(r[208], GL_ZERO) : dst;
            // SRC_ALPHA_SATURATE is only a valid source factor; its alpha is one.
            if (sa == GL_SRC_ALPHA_SATURATE) sa = GL_ONE;
            if (dst == GL_SRC_ALPHA_SATURATE) dst = GL_ONE;
            if (da == GL_SRC_ALPHA_SATURATE) da = GL_ONE;
            glBlendFuncSeparate(src, dst, sa, da);
        }
        if (fresh || o[BLENDOP] != snap[BLENDOP] || o[SEPALPHA] != snap[SEPALPHA])
            glBlendEquationSeparate(blend_op(r[171]), blend_op(r[206] ? r[209] : r[171]));
        if (fresh || o[BLENDFACTOR] != snap[BLENDFACTOR]) {
            float rgba[4];
            d3d_argb(r[193], rgba);
            glBlendColor(rgba[0], rgba[1], rgba[2], rgba[3]);
        }
    }
    bool stencil = depth_buffer && r[52];
    bool stencil_was = !all && dev->gl_depth_buf && o[STENCIL];
    if (all || stencil != stencil_was) capability(GL_STENCIL_TEST, stencil);
    if (stencil) {
        bool fresh = !stencil_was;
        if (fresh || memcmp(o + SFAIL, snap + SFAIL, (SWMASK - SFAIL + 1) * sizeof(*o)) != 0 ||
            o[TWOSIDED] != snap[TWOSIDED] ||
            memcmp(o + CCW_SFAIL, snap + CCW_SFAIL, 4 * sizeof(*o)) != 0) {
            glStencilMask(r[59]);
            glStencilFunc(compare(r[56]), r[57], r[58]);
            glStencilOp(stencil_op(r[53]), stencil_op(r[54]), stencil_op(r[55]));
            if (r[185]) {
                glStencilFuncSeparate(GL_BACK, compare(r[189]), r[57], r[58]);
                glStencilOpSeparate(GL_BACK, stencil_op(r[186]), stencil_op(r[187]), stencil_op(r[188]));
            }
        }
    }
    if (CHANGED(SLOPEBIAS) || CHANGED(DEPTHBIAS)) {
        float slope = float_state(r[175]), offset = float_state(r[195]);
        capability(GL_POLYGON_OFFSET_FILL, slope != 0.0f || offset != 0.0f);
        if (slope != 0.0f || offset != 0.0f) glPolygonOffset(slope, offset / 0.00000011920929f);
    }
#undef CHANGED

    dev->gl_raster_valid = true;
    dev->gl_raster_serial = dev->gl_state_serial;
    dev->gl_depth_buf = depth_buffer;
    dev->gl_has_alpha = has_alpha;
    dev->gl_viewport = *v;
    dev->gl_scissor = s->scissor;
    memcpy(dev->gl_rs_cached, snap, sizeof(snap));
}

static void fence_stream(D3dUploadStream *s) {
    for (unsigned i = 0; s->unfenced && i < ARRAY_COUNT(s->fences); ++i) {
        if (!(s->unfenced & (1u << i))) continue;
        s->unfenced &= ~(1u << i);
        if (s->fences[i]) glDeleteSync(s->fences[i]);
        s->fences[i] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        if (!s->fences[i]) {
            // Without a fence the region can never be reused safely.
            (void)glGetError();
            s->mapping_failed = true;
        }
    }
}

void d3d_fence_upload_streams(D3dDevice *dev) {
    fence_stream(&dev->up_vb);
    fence_stream(&dev->up_ib);
}

void d3d_destroy_upload_stream(D3dUploadStream *stream) {
    for (unsigned i = 0; i < ARRAY_COUNT(stream->fences); ++i)
        if (stream->fences[i]) glDeleteSync(stream->fences[i]);
    // Deleting a persistently mapped buffer ends its mapping. GL retains the
    // backing storage for earlier commands, including draws still in flight.
    d3d_gl_forget_buffer(stream->persistent_name);
    d3d_gl_forget_buffer(stream->name);
    glDeleteBuffers(1, &stream->persistent_name);
    glDeleteBuffers(1, &stream->name);
}

static size_t align_upload(size_t offset, unsigned alignment) {
    return (offset + alignment - 1) / alignment * alignment;
}

// Return SIZE_MAX to use the mutable stream for this draw. Never wait for
// the GPU: only reuse a region after its last draw has passed the fence.
static size_t coherent_upload(GLenum target, D3dUploadStream *s,
                              const void *data, size_t bytes, unsigned alignment) {
    size_t region_size = s->capacity / 2;
    if (!gles_ext.buffer_storage || s->mapping_failed || !bytes ||
        bytes + alignment - 1 > region_size) return SIZE_MAX;

    if (!s->mapped) {
        const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT_EXT | GL_MAP_COHERENT_BIT_EXT;
        size_t total = ARRAY_COUNT(s->fences) * region_size;
        glGenBuffers(1, &s->persistent_name);
        if (!s->persistent_name) goto fail;
        d3d_gl_bind_buffer(target, s->persistent_name);
        gles_ext.buffer_storage(target, total, NULL, flags);
        s->mapped = glMapBufferRange(target, 0, total, flags);
        if (!s->mapped) goto fail;
        recomp_android_log(ANDROID_LOG_INFO, "recomp", "Coherent UP %s stream: %zu bytes",
                           target == GL_ARRAY_BUFFER ? "vertex" : "index", total);
    }

    size_t base = align_upload(s->cursor, alignment);
    if (base + bytes > (s->region + 1) * region_size) {
        unsigned next = (s->region + 1) % ARRAY_COUNT(s->fences);
        // A region left in this frame has no fence until the next present.
        if (s->unfenced & (1u << next)) return SIZE_MAX;
        if (s->fences[next]) {
            GLenum status = glClientWaitSync(s->fences[next], 0, 0);
            if (status == GL_TIMEOUT_EXPIRED) return SIZE_MAX;
            if (status == GL_WAIT_FAILED) goto fail;
            glDeleteSync(s->fences[next]);
            s->fences[next] = NULL;
        }
        // ANGLE ends the open render pass for a fence, and a tiled GPU then
        // stores and reloads the whole frame. Fence at the frame boundary.
        s->unfenced |= 1u << s->region;
        s->region = next;
        base = align_upload(next * region_size, alignment);
    }
    memcpy(s->mapped + base, data, bytes);
    s->cursor = base + bytes;
    d3d_gl_bind_buffer(target, s->persistent_name);
    s->bound_name = s->persistent_name;
    return base;

fail:
    (void)glGetError();
    s->mapping_failed = true;
    recomp_android_log(ANDROID_LOG_WARN, "recomp", "Coherent UP stream unavailable; using mutable storage");
    return SIZE_MAX;
}

// ANGLE/Vulkan pays for replacing a backing allocation on each tiny UP
// draw. Append to unused ranges instead. Orphan before wrapping: queued
// draws keep their old store, so an unsynchronized map never overlaps them.
static size_t stream_up_buffer(GLenum target, D3dUploadStream *stream,
                               const void *data, size_t bytes, unsigned alignment) {
    size_t mapped_base = coherent_upload(target, stream, data, bytes, alignment);
    if (mapped_base != SIZE_MAX) return mapped_base;
    d3d_gl_bind_buffer(target, stream->name);
    stream->bound_name = stream->name;
    if (bytes && bytes <= stream->capacity) {
        size_t base = align_upload(stream->next, alignment);
        if (base > stream->capacity - bytes) {
            glBufferData(target, (GLsizeiptr)stream->capacity, NULL, GL_STREAM_DRAW);
            if (glGetError() != GL_NO_ERROR) goto fallback;
            base = 0;
        }
        void *mapped = glMapBufferRange(target, (GLintptr)base, (GLsizeiptr)bytes,
                                        GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
        if (!mapped) {
            (void)glGetError();
            goto fallback;
        }
        memcpy(mapped, data, bytes);
        if (!glUnmapBuffer(target)) goto fallback;
        stream->next = base + bytes;
        return base;
    }

    // Native Mali uses exact-size uploads. A large one-off draw also
    // replaces the store, so the next append must allocate a fresh arena.
    stream->next = stream->capacity;
    glBufferData(target, (GLsizeiptr)bytes, data, GL_STREAM_DRAW);
    return 0;

fallback:
    // On a failed orphan/map/unmap, never draw from or reuse the stale
    // range. Retry the entire payload through the regular upload path.
    stream->capacity = stream->next = 0;
    recomp_android_log(ANDROID_LOG_WARN, "recomp", "UP upload arena unavailable; using direct uploads");
    glBufferData(target, (GLsizeiptr)bytes, data, GL_STREAM_DRAW);
    return glGetError() == GL_NO_ERROR ? 0 : SIZE_MAX;
}

void d3d_ffp_invalidate_buffer(D3dDevice *dev, GLuint name) {
    for (unsigned i = 0; i < ARRAY_COUNT(dev->vb_attr); ++i)
        if (dev->vb_attr[i].buffer == name) dev->vb_attr[i].stride = 0;
}

static bool bind_vertices(D3dDevice *dev, const VertexLayout *layout,
                          uint32_t first, uint32_t end, const uint8_t *up_data, uint32_t up_stride,
                          uint32_t *stream_vertex) {
    if (!dev->gl_vao_inited) {
        for (unsigned i = 0; i < ATTR_COUNT; ++i) {
            glDisableVertexAttribArray(i);
            glVertexAttrib4f(i, 0, 0, 0, 1);
        }
        glVertexAttrib4f(ATTR_DIFFUSE, 1, 1, 1, 1);
        glVertexAttrib4f(ATTR_SPECULAR, 0, 0, 0, 0);
        glVertexAttrib3f(ATTR_NORMAL, 0, 0, 1);
        dev->gl_attr_mask = 0;
        dev->gl_vao_inited = true;
    }
    size_t up_base = 0;
    if (up_data) {
        size_t vertex_bytes = (size_t)end * up_stride;
        if (!up_stride || up_stride > 2048 || vertex_bytes > 64 * 1024 * 1024) return false;
        // Pass the append offset to DrawArrays/DrawElementsBaseVertex rather
        // than redefining every VAO attribute for each tiny streamed draw.
        up_base = stream_up_buffer(GL_ARRAY_BUFFER, &dev->up_vb, up_data,
                                   vertex_bytes, stream_vertex ? up_stride : 16);
        if (up_base == SIZE_MAX) return false;
        if (dev->up_attr_buffer != dev->up_vb.bound_name) {
            memset(dev->up_attr, 0, sizeof(dev->up_attr));
            dev->up_attr_buffer = dev->up_vb.bound_name;
        }
        if (stream_vertex) {
            *stream_vertex = (uint32_t)(up_base / up_stride);
            up_base = 0;
        }
    }
    uint32_t bound = 0;
    D3dBuffer *buffer = NULL;
    uint32_t new_mask = 0;
    for (unsigned i = 0; i < layout->count; ++i) {
        const D3dElement *e = &layout->elements[i];
        unsigned attr = attr_location(e);
        if (attr == ATTR_COUNT) continue;
        if (up_data && e->stream) return false;
        const D3dStream *stream = &dev->rstate.streams[e->stream];
        unsigned stride = up_data ? up_stride : stream->stride;
        size_t offset = up_data ? up_base : stream->offset;
        unsigned size = element_types[e->type].bytes;
        if (!stride || (uint32_t)e->offset + size > stride) return false;
        if (!up_data) {
            if (!buffer || stream->object != bound) {
                buffer = stream->object ? dev->rbind.streams[e->stream] : NULL;
                if (!buffer || !d3d_bind_buffer(buffer)) return false;
                bound = stream->object;
            }
            if ((uint64_t)stream->offset + (uint64_t)(end - 1) * stride + e->offset + size >
                buffer->length) return false;
        }
        size_t ptr = offset + (size_t)first * stride + e->offset;
        if (!up_data) {
            // A vertex-buffer attribute keeps its binding across draws that
            // reuse the same buffer, stride and offset.
            if (dev->vb_attr[attr].stride != stride || dev->vb_attr[attr].buffer != buffer->name ||
                dev->vb_attr[attr].pointer != ptr || dev->vb_attr[attr].type != e->type) {
                glVertexAttribPointer(attr, element_types[e->type].count, element_types[e->type].type,
                                      element_types[e->type].norm, stride, (void *)(uintptr_t)ptr);
                dev->vb_attr[attr].buffer = buffer->name;
                dev->vb_attr[attr].stride = stride;
                dev->vb_attr[attr].pointer = ptr;
                dev->vb_attr[attr].type = e->type;
            }
            dev->up_attr[attr].stride = 0;
        } else {
            bool fixed_up = ptr == e->offset;
            if (!fixed_up || dev->up_attr[attr].stride != stride ||
                dev->up_attr[attr].offset != e->offset || dev->up_attr[attr].type != e->type) {
                glVertexAttribPointer(attr, element_types[e->type].count, element_types[e->type].type,
                                      element_types[e->type].norm, stride, (void *)(uintptr_t)ptr);
                dev->up_attr[attr].stride = fixed_up ? (uint16_t)stride : 0;
                dev->up_attr[attr].offset = e->offset;
                dev->up_attr[attr].type = e->type;
            }
            dev->vb_attr[attr].stride = 0;
        }
        uint32_t bit = 1u << attr;
        if (!(dev->gl_attr_mask & bit)) glEnableVertexAttribArray(attr);
        new_mask |= bit;
    }
    uint32_t to_disable = dev->gl_attr_mask & ~new_mask;
    while (to_disable) {
        unsigned bit = (unsigned)__builtin_ctz(to_disable);
        glDisableVertexAttribArray(bit);
        to_disable &= to_disable - 1u;
    }
    dev->gl_attr_mask = new_mask;
    return true;
}

static unsigned draw_count(unsigned type, unsigned primitives) {
    switch (type) {
    case 1: return primitives;
    case 2: return primitives * 2;
    case 3: return primitives + 1;
    case 4: return primitives * 3;
    case 5: case 6: return primitives + 2;
    default: return 0;
    }
}

static uint32_t index_at(const void *data, unsigned i, unsigned size) {
    uint32_t index = 0;
    memcpy(&index, (const uint8_t *)data + (size_t)i * size, size);
    return index;
}

static bool draw_indexed(D3dDevice *dev, const VertexLayout *layout, GLenum mode,
                         unsigned count, int32_t base, unsigned start, unsigned minimum,
                         unsigned vertices, const uint8_t *up_data, uint32_t up_stride,
                         const uint8_t *cpu_indices, uint32_t up_format) {
    D3dBuffer *ib = up_data ? NULL : (dev->rstate.indices ? dev->rbind.indices : NULL);
    if (up_data ? !cpu_indices : !ib) return false;
    uint32_t format = up_data ? up_format : ib->format;
    if (format != 101 && format != 102) return false;
    unsigned size = format == 101 ? 2 : 4;
    uint64_t byte_start = (uint64_t)start * size, byte_count = (uint64_t)count * size;
    if (ib && byte_start + byte_count > ib->length) return false;
    // UP indices, or the recorded copy of the guest's range for a negative base.
    const void *data = cpu_indices;
    if (base < 0 && !data) return false;
    if (!vertices || (int64_t)base + minimum < 0 ||
        (int64_t)base + minimum + vertices > UINT32_MAX) return false;
    bool native_base = ib && base && gles_ext.draw_elements_base_vertex;
    uint32_t first = !native_base && base > 0 ? (uint32_t)base : 0;
    uint32_t end = (uint32_t)((int64_t)base + minimum + vertices);
    uint32_t stream_vertex = 0;
    if (!bind_vertices(dev, layout, first, end, up_data, up_stride,
                       up_data && gles_ext.draw_elements_base_vertex ? &stream_vertex : NULL))
        return false;
    size_t offset;
    if (base < 0) {
        // Retain the guest index bounds check even on the native path.
        uint32_t *rebased = native_base ? NULL : malloc((size_t)count * sizeof(*rebased));
        if (!native_base && !rebased) return false;
        for (unsigned i = 0; i < count; ++i) {
            int64_t idx = (int64_t)base + index_at(data, i, size);
            if (idx < 0 || idx >= end) { free(rebased); return false; }
            if (rebased) rebased[i] = (uint32_t)idx;
        }
        if (native_base) {
            if (!d3d_bind_buffer(ib)) return false;
            offset = (size_t)byte_start;
        } else {
            offset = stream_up_buffer(GL_ELEMENT_ARRAY_BUFFER, &dev->up_ib,
                                      rebased, count * sizeof(*rebased), sizeof(*rebased));
            free(rebased);
            size = 4;
        }
    } else if (up_data) {
        offset = stream_up_buffer(GL_ELEMENT_ARRAY_BUFFER, &dev->up_ib, data, (size_t)byte_count, size);
    } else {
        if (!d3d_bind_buffer(ib)) return false;
        offset = (size_t)byte_start;
    }
    if (offset == SIZE_MAX) return false;
    GLenum type = size == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
    const void *indices = (const void *)(uintptr_t)offset;
    if (native_base || stream_vertex)
        gles_ext.draw_elements_base_vertex(mode, (GLsizei)count, type, indices,
                                           native_base ? base : (GLint)stream_vertex);
    else glDrawElements(mode, (GLsizei)count, type, indices);
    return true;
}

// Log one representative draw for each FVF/state shape, not every draw.
// This lets us distinguish absent guest geometry from rejected GL work.
static bool audit_shape(const D3dDevice *dev, const VertexLayout *layout, uint32_t type,
                        bool indexed, uint32_t up_stride, const char *result) {
    if (!recomp_audit_draws) return false;
    static uint64_t seen[96];
    static unsigned used;
    const D3dState *s = &dev->rstate;
    bool offscreen = s->viewport.width != dev->params.width;
    bool world = !offscreen && s->viewport.height != dev->params.height;
    uint64_t shape = s->fvf | ((uint64_t)*result << 32) | ((uint64_t)type << 40) |
                     ((uint64_t)(up_stride != 0) << 43) | ((uint64_t)indexed << 44) |
                     ((uint64_t)(s->declaration != 0) << 45) | ((uint64_t)layout->rhw << 46) |
                     ((uint64_t)offscreen << 47) | ((uint64_t)world << 48) |
                     ((uint64_t)(s->rs[7] != 0) << 49) | ((uint64_t)(s->rs[15] != 0) << 50) |
                     ((uint64_t)(s->rs[137] != 0) << 51);
    for (unsigned i = 0; i < used; ++i) if (seen[i] == shape) return false;
    if (used == ARRAY_COUNT(seen)) return false;
    seen[used++] = shape;
    return true;
}

static void audit_state(const D3dDevice *dev, const VertexLayout *layout, uint32_t type,
                        bool indexed, uint32_t up_stride, unsigned count, int samples) {
    const D3dState *s = &dev->rstate;
    const D3dViewport *v = &s->viewport;
    const float *p = s->transforms[3], *view = s->transforms[2], *world = s->transforms[256];
    D3dImage *tex = s->textures[0] ? dev->rbind.textures[0] : NULL;
    recomp_android_log(ANDROID_LOG_INFO, "recomp",
        "Draw OK frame=%llu fvf=%#x decl=%#x RHW=%d UP=%u indexed=%d count=%u type=%u "
        "vp=%u,%u/%ux%u samples=%d depth=%u/%u/%u cull=%u scissor=%u light=%u "
        "tex=%#x/%u/%ux%u op=%u/%u blend=%u/%u/%u alpha=%u/%u/%u clip=%#x stencil=%u "
        "P=%g,%g,%g,%g,%g Vt=%g,%g,%g Wt=%g,%g,%g",
        (unsigned long long)dev->frame, s->fvf, s->declaration, layout->rhw,
        up_stride, indexed, count, type, v->x, v->y, v->width, v->height, samples,
        s->rs[7], s->rs[14], s->rs[23], s->rs[22], s->rs[174], s->rs[137], s->textures[0],
        tex ? tex->format->id : 0, tex ? tex->sub[0].width : 0, tex ? tex->sub[0].height : 0,
        s->tss[0][1], s->tss[0][4], s->rs[27], s->rs[19], s->rs[20],
        s->rs[15], s->rs[25], s->rs[24], s->rs[152], s->rs[52], p[0], p[5], p[10], p[11], p[14],
        view[12], view[13], view[14], world[12], world[13], world[14]);
}

static void row_multiply(float v[4], const float m[16]) {
    float out[4] = {0};
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 0; j < 4; ++j) out[i] += v[j] * m[j * 4 + i];
    memcpy(v, out, sizeof(out));
}

// Draw audits run with BR_GLES_SYNC semantics (see gles_platform.c), so the
// guest buffers still hold the data this draw was recorded with.
static void audit_vertices(const D3dDevice *dev, const VertexLayout *l, const D3dDrawCall *call,
                           unsigned count) {
    const D3dState *s = &dev->rstate;
    if (l->rhw) return;
    const D3dElement *p = NULL, *color = NULL;
    for (unsigned i = 0; i < l->count; ++i) {
        const D3dElement *e = &l->elements[i];
        if (e->usage == 0 && !e->index) p = e;
        if (e->usage == 10 && !e->index && e->type == 4) color = e;
    }
    if (!p || p->type != 2) return;
    const D3dStream *stream = &s->streams[p->stream];
    D3dBuffer *vb = call->up ? NULL : dev->rbind.streams[p->stream];
    D3dBuffer *ib = call->indexed && !call->up ? dev->rbind.indices : NULL;
    if ((!call->up && !vb) || (call->indexed && !call->up && !ib)) return;
    const uint8_t *vertices = call->up ? call->up_vertices : guest_ptr(vb->data + stream->offset);
    unsigned stride = call->up ? call->up_stride : stream->stride;
    const void *indices = ib ? guest_ptr(ib->data) : call->cpu_indices;
    unsigned size = (ib ? ib->format : call->up_format) == 101 ? 2 : 4;
    unsigned start = ib || !call->indexed ? call->start : 0;
    float clip[3][4] = {{0}};
    float xy[3][2] = {{0}};
    uint32_t indices_seen[3] = {0};
    uint32_t diffuse[3] = {0};
    for (unsigned i = 0; i < 3 && i < count; ++i) {
        int64_t vi = (int64_t)call->base + (call->indexed ? index_at(indices, start + i, size) : start + i);
        if (vi < 0 || (vb && (uint64_t)vi * stride + p->offset + 12 + stream->offset > vb->length))
            return;
        const uint8_t *data = vertices + (size_t)vi * stride;
        memcpy(clip[i], data + p->offset, 12);
        clip[i][3] = 1.0f;
        if (color && color->stream == p->stream) memcpy(diffuse + i, data + color->offset, 4);
        row_multiply(clip[i], s->transforms[256]);
        row_multiply(clip[i], s->transforms[2]);
        row_multiply(clip[i], s->transforms[3]);
        xy[i][0] = clip[i][0] / clip[i][3];
        xy[i][1] = clip[i][1] / clip[i][3];
        indices_seen[i] = (uint32_t)vi;
    }
    float area = (xy[1][0] - xy[0][0]) * (xy[2][1] - xy[0][1]) -
                 (xy[1][1] - xy[0][1]) * (xy[2][0] - xy[0][0]);
    recomp_android_log(ANDROID_LOG_INFO, "recomp",
        "XYZ stride=%u offset=%u indices=%u,%u,%u diffuse=%#x,%#x,%#x "
        "clip=(%.4g,%.4g,%.4g,%.4g) (%.4g,%.4g,%.4g,%.4g) (%.4g,%.4g,%.4g,%.4g) area=%g",
        stride, p->offset, indices_seen[0], indices_seen[1], indices_seen[2],
        diffuse[0], diffuse[1], diffuse[2],
        clip[0][0], clip[0][1], clip[0][2], clip[0][3], clip[1][0], clip[1][1], clip[1][2],
        clip[1][3], clip[2][0], clip[2][1], clip[2][2], clip[2][3], area);
}

static void audit_reject(const D3dDevice *dev, const VertexLayout *layout, uint32_t type,
                         bool indexed, uint32_t up_stride, unsigned count, const char *result) {
    if (!audit_shape(dev, layout, type, indexed, up_stride, result)) return;
    recomp_android_log(ANDROID_LOG_INFO, "recomp",
        "Draw %s frame=%llu fvf=%#x RHW=%d UP=%u indexed=%d count=%u type=%u",
        result, (unsigned long long)dev->frame, dev->rstate.fvf, layout->rhw,
        up_stride, indexed, count, type);
}

// GL thread. The guest validated the call and sent the state, bindings and
// resource contents it needs; a draw that still cannot be expressed in GL is
// dropped (and described once when draw audits are enabled).
void d3d_ffp_draw(D3dDevice *dev, const D3dDrawCall *call) {
    static const GLenum modes[] = {0, GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_TRIANGLES,
                                   GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN};
    uint32_t type = call->type;
    bool indexed = call->indexed;
    uint32_t up_stride = call->up ? call->up_stride : 0;
    if (type == 0 || type >= ARRAY_COUNT(modes) || !call->primitives) return;
    const D3dState *s = &dev->rstate;
    if (s->vs || s->ps) return;
    D3dSurface *target = dev->rbind.target, *depth = dev->rbind.depth;
    VertexLayout scratch_layout;
    unsigned count = draw_count(type, call->primitives);
    const VertexLayout *layout = target ? resolve_vertex_layout(s, dev->rbind.decl, &scratch_layout) : NULL;
    static const VertexLayout empty_layout = {0};
#define AUDIT(result) audit_reject(dev, layout ? layout : &empty_layout, type, indexed, up_stride, count, result)
    if (!target || !layout) {
        AUDIT("Layout");
        return;
    }
    if (!d3d_bind_draw_fbo(dev, target, depth)) {
        AUDIT("Framebuffer");
        return;
    }
    Program *program;
    D3dImage *images[D3D_STAGES];
    D3dImage *const *draw_images;
    if (__builtin_expect(dev->gl_cache_valid && dev->gl_key_program &&
                         dev->gl_key_serial == dev->gl_state_serial, 1)) {
        program = (Program *)dev->gl_key_program;
        draw_images = dev->gl_key_images;
    } else {
        ProgramKey key;
        make_key(s, dev->rbind.textures, layout, &key, images);
        program = find_program(dev, &key);
        if (!program || !program->handle) {
            AUDIT("Program");
            return;
        }
        dev->gl_key_program = program;
        dev->gl_key_serial = dev->gl_state_serial;
        memcpy(dev->gl_key_images, images, sizeof(images));
        draw_images = dev->gl_key_images;
    }
    program_state(dev, program);
    if (!bind_textures(dev, &program->key, target, draw_images)) {
        AUDIT("Textures");
        return;
    }
    unsigned id = target->image->format->id;
    raster_state(dev, depth != NULL, id != D3D_X8R8G8B8 && id != 20 && id != 23 && id != 33);
    if (!dev->gl_cache_valid) {
        glBindVertexArray(dev->vao);
        d3d_gl_forget_buffer(0);
        dev->gl_cache_valid = true;
    }
    bool audit = audit_shape(dev, layout, type, indexed, up_stride, "OK");
    GLuint query = 0, samples = 0;
    if (audit) {
        glGenQueries(1, &query);
        glBeginQuery(GL_ANY_SAMPLES_PASSED, query);
    }
    const uint8_t *up_data = call->up ? call->up_vertices : NULL;
    bool drew = false;
    if (indexed) {
        drew = draw_indexed(dev, layout, modes[type], count, call->base, call->start, call->minimum,
                            call->vertices, up_data, up_stride, call->cpu_indices, call->up_format);
    } else {
        uint32_t stream_vertex = 0;
        drew = (uint64_t)call->start + count <= UINT32_MAX &&
               bind_vertices(dev, layout, 0, call->start + count, up_data, up_stride, &stream_vertex);
        if (drew) glDrawArrays(modes[type], call->start + stream_vertex, count);
    }
    if (query) {
        glEndQuery(GL_ANY_SAMPLES_PASSED);
        glGetQueryObjectuiv(query, GL_QUERY_RESULT, &samples);
        glDeleteQueries(1, &query);
    }
    if (recomp_audit_draws) {
        GLenum error = glGetError();
        if (error != GL_NO_ERROR) {
            static unsigned errors;
            if (errors < 8) {
                ++errors;
                recomp_android_log(ANDROID_LOG_ERROR, "recomp", "GLES draw error %#x (FVF %#x)",
                                   error, s->fvf);
            }
            return;
        }
    }
    if (!drew) {
        AUDIT(indexed ? "Indices/vertices" : "Vertices");
        return;
    }
    if (audit) {
        audit_state(dev, layout, type, indexed, up_stride, count, (int)samples);
        audit_vertices(dev, layout, call, count);
    }
#undef AUDIT
    ++dev->frame_draws;
}

void d3d_ffp_destroy(D3dDevice *dev) {
    dev->gl_key_program = NULL;
    if (!dev->programs) return;
    for (unsigned i = 0; i < ARRAY_COUNT(dev->programs->buckets); ++i) {
        Program *p = dev->programs->buckets[i];
        while (p) {
            Program *next = p->next;
            if (p->handle) glDeleteProgram(p->handle);
            free(p);
            p = next;
        }
    }
    free(dev->programs);
    dev->programs = NULL;
}
