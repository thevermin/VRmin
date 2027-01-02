#pragma once
#include <android/asset_manager.h>
// Mirador de VRmin. Coordenadas locales en metros: +z apunta al frente.
// Intersecciones analíticas con el casco y los bancos, sin ray marching.
static std::atomic<int> auroraMinute{0};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeAuroraTime(JNIEnv *,jclass,jint minute) {
    auroraMinute=std::clamp(int(minute),0,1439);
}
static std::atomic<int> sirocoMinute{1104}, cuevaMinute{1110}, ciudadMinute{1235};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSirocoTime(JNIEnv *,jclass,jint minute) {
    sirocoMinute=std::clamp(int(minute),0,1439);
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeCuevaTime(JNIEnv *,jclass,jint minute) {
    cuevaMinute=std::clamp(int(minute),0,1439);
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeCiudadTime(JNIEnv *,jclass,jint minute) {
    ciudadMinute=std::clamp(int(minute),0,1439);
}
// Each strip contains low-frequency rock irradiance and sky radiance.
// Interpolate the same two keys in the sky cache, both eyes and reflections.
static void auroraLight(App &app) {
    auto &a=app.aurora;
    constexpr float keys[]={0,270,367,510,720,1060,1155,1440};
    float minute=std::clamp(app.clock.value,0.f,1440.f);
    int k=0;
    while(k<6 && minute>=keys[k+1]) ++k;
    float t=(minute-keys[k])/(keys[k+1]-keys[k]);
    glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_2D,a.lighting);
    glUniform3f(a.lightKeys,float(k),float((k+1)%7),t*t*(3.f-2.f*t));
}
static bool renderAurora(App &app, const XrView &view,bool boat) {
    auto &a = app.aurora;
    if (!a.program) {
        if (a.failed) return false;
        const char *vs = R"(#version 300 es
uniform mat3 basis;
uniform vec4 tangents;
out highp vec3 ray;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    ray = basis * vec3(mix(tangents.xz, tangents.yw, p), -1.);
    gl_Position = vec4(p * 2. - 1., 1., 1.);
})";
        const char *fs = R"(#version 300 es
precision highp float;
in highp vec3 ray;
uniform vec3 eye;
uniform vec4 aperture;
uniform vec3 spill;
uniform vec2 spillAt;
uniform float phase, daylight, moonFade;
uniform vec3 solar;
float day, dawn;
vec3 sun;
uniform bool meshOn, linearOutput, hasTerrain;
uniform highp sampler2D terrain, shore;
uniform bool hasShore;
uniform vec4 centers[2];
uniform vec2 sizes[2];
uniform vec3 echoRight[2],echoUp[2];
uniform highp sampler2D mirror0,mirror1;
// La superficie del agua refleja la pose de cada ventana en coordenadas del lago.
vec3 echoWater(vec3 c,vec3 r,vec4 center,vec2 size,vec3 right,vec3 up,highp sampler2D screen) {
    if(center.w<=0.) return c;
    // Un espejo exacto en el agua: a 22 cm por debajo del piso del bote, donde se apoya la orilla (lake_echo.h).
    const float plane=-.22;
    vec3 origin=vec3(eye.x,2.*plane-eye.y,eye.z);
    vec3 normal=cross(right,up);
    float den=dot(normal,r);
    if(abs(den)<.08 || r.y<=.001) return c;
    float t=dot(normal,center.xyz-origin)/den;
    if(t<=0.) return c;
    vec3 delta=origin+t*r-center.xyz;
    vec2 uv=.5+vec2(dot(delta,right),dot(delta,up))/max(size,vec2(.01));
    vec2 edge=min(uv,1.-uv);
    if(min(edge.x,edge.y)<=0.) return c;
    vec4 texel=textureLod(screen,uv,0.);
    float k=center.w*smoothstep(0.,.09,min(edge.x,edge.y))*(.48-.13*day);
    return c+k*max(vec3(0.),texel.rgb-c*texel.a);
}
out vec4 color;
const float tau = 6.283185307;
float hash(vec2 p) {
    vec3 q = fract(p.xyx * vec3(.1031,.1030,.0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
// Ruido periódico: la vista también es continua al mirar hacia atrás.
float noise1(float u, float n) {
    float x = u*n, i = floor(x), f = fract(x);
    return mix(hash(vec2(mod(i,n),n)),hash(vec2(mod(i+1.,n),n)),f*f*(3.-2.*f));
}
float ridge(float u) {
    return .52*noise1(u,13.) + .24*noise1(u,38.) + .14*noise1(u,97.)
         + .07*noise1(u,253.) + .03*noise1(u,701.);
}
uniform bool bakeSky, cachedSky;
uniform highp sampler2D skyAtlas, lightAtlas;
uniform vec3 lightKeys;
uniform bool bakedLight;
vec4 illumination(float u,float y,float row) {
    float v=(row+.5+127.*clamp(y,0.,1.))/1792.;
    return mix(textureLod(lightAtlas,vec2(u,v+lightKeys.x/7.),0.),
               textureLod(lightAtlas,vec2(u,v+lightKeys.y/7.),0.),lightKeys.z);
}
// Only the slow, distant light field is shared. Keep the discs, stars,
// silhouettes and all view-dependent water detail at eye resolution.
vec3 atmosphere(vec3 d,float u) {
    float y=max(d.y,0.);
    vec3 c=vec3(0.);
    vec3 skyBase=bakedLight ? illumination(u,y,128.).rgb : vec3(0.);
    if (day < 1.) {
    if(bakedLight) c=skyBase;
    else {
    c = mix(vec3(.035,.054,.15),vec3(.28,.45,.58),exp(-y*5.5));
    c += vec3(.41,.15,.09)*exp(-y*12.)*max(0.,-d.x);
    }
    if (y > .065 && y < .96) {
        float a = u*tau;
        float bend = sin(3.*a+phase) + .45*sin(7.*a-2.*phase);
        float base = .315+.11*bend+.022*sin(16.*a+phase);
        float h = y-base;
        float fold = u+.009*bend+.023*h+.004*sin(5.*a+phase);
        float bands = .42+.33*noise1(fold,71.)+.25*noise1(fold,347.);
        float veil = smoothstep(-.045,.035,h)*exp(-max(0.,h)*7.);
        vec3 tint = mix(vec3(.045,.94,.64),vec3(.49,.21,.89),smoothstep(.015,.26,h));
        float second = y-.48-.083*sin(4.*a-phase)-.045*bend;
        c += (.58+.26*sin(a+phase)+.12*cos(6.*a-phase))*bands*
             (veil*tint + vec3(.22,.46,.86)*.54*exp(-abs(second)*13.))*(1.-smoothstep(.76,.96,y));
    }
    }
    if (day > 0.) {
        float sunDist=length(d-sun);
        float haze=exp(-3.8*y);
        vec3 blue=mix(vec3(.128,.39,.69),vec3(.94,.96,.97),haze);
        blue=mix(blue,vec3(.99,.39,.16),dawn*exp(-3.*y)*.88);
        if(bakedLight) blue=skyBase;
        float corona=exp(-sunDist*4.);
        if (hasShore && y>.09 && y<.86) {
            float drift=fract(u+.004*sin(phase)+.046*y);
            vec2 weather=textureLod(shore,vec2((3072.5+3071.*drift)/6144.,
                (608.5+239.*(y-.09)/.77)/848.),0.).rg;
            vec3 cloud=mix(vec3(.44,.54,.67),vec3(1.,.987,.97),weather.g);
            cloud+=dawn*vec3(.23,.03,-.14)+.26*corona;
            blue=mix(blue,cloud,.93*weather.r);
        }
        blue+=vec3(1.,.80,.55)*(.62*corona);
        c=mix(c,blue,day);
        c+=vec3(.69,.25,.08)*dawn*exp(-2.6*sunDist);
    }
    return c;
}
vec4 mountain(vec3 d, float u, float y, bool waterView) {
        vec4 rock;
        if(bakedLight) {
            vec4 L=illumination(u,y/.32,0.);
            // Project a stereo ray from the same physical lake coordinates as
            // the shore. Invert vertical displacement for the mirrored ray.
            vec3 offset=vec3(eye.x,waterView ? -eye.y-.44 : eye.y,eye.z);
            offset.y-=1.58;
            offset=clamp(offset,vec3(-4.),vec3(4.))*(L.a/500.);
            float az=u+dot(offset.xz,vec2(d.z,-d.x))/tau;
            float h=y+offset.y-y*dot(offset,d);
            rock=textureLod(terrain,vec2(az,h/.32),0.);
            rock.rgb=(rock.rgb+vec3(.055,.076,.09)*day*rock.a)*(2.*L.rgb);
            rock.rgb+=vec3(.052,.015,-.025)*dawn*rock.a;
        } else {
        rock = textureLod(terrain,vec2(u,y/.32),0.);
        vec3 snow=rock.rgb*vec3(1.48,1.26,1.07)+vec3(.084,.11,.125)*rock.a;
        float warmth=smoothstep(.23,.79,rock.r);
        snow+=dawn*vec3(.32,.065,-.12)*warmth*rock.a;
        snow+=vec3(.028,.046,.054)*rock.a*exp(-y*11.);
        rock.rgb*=vec3(.73,.81,.90);
        rock.rgb=mix(rock.rgb,snow,day);
        }
        return rock;
}
vec3 sky(vec3 d, float u, float footprint, bool waterView, float sparkle) {
    float y = max(d.y,0.);
    vec4 rock=vec4(0.);
    if (hasTerrain && y < .32) {
        // The lower strip of the atlas holds the distant mirrored relief.
        // The near shore, boat, waves and glints retain stereo and full frame rate.
        if(waterView && cachedSky) {
            rock=textureLod(skyAtlas,vec2(u,(512.+clamp(y*500.,.5,159.5))/672.),0.);
            rock.rgb*=2.;
        } else rock=mountain(d,u,y,waterView);
        if(rock.a==1.) return rock.rgb;
    }
    vec3 c=cachedSky ? 2.*textureLod(skyAtlas,vec2(u,clamp(y*512.,.5,511.5)/672.),0.).rgb : atmosphere(d,u);
    if(day<1.) {
    vec3 night=vec3(0.);
    if (!waterView && y > .035) {
        vec2 s = d.xz / (1.+y) * 180.;
        vec2 id = floor(s);
        float k = hash(id);
        if(k>.928) {
        vec2 pt = fract(s)-.26-.48*vec2(hash(id+5.),hash(id+11.));
        // Area-filter the fixed celestial field as render resolution changes.
        float pixel = footprint/(1.+y);
        float radius = min(.26,sqrt(.018+.58*pixel*pixel));
        float glow = 1.-smoothstep(0.,radius,length(pt));
        night += vec3(.69,.86,1.) * smoothstep(.928,1.,k) * glow * (.018/(radius*radius));
    }
    }
    // Move continuously with the solar clock, including across midnight.
    if(moonFade>0.) {
    vec3 lunar = d-normalize(vec3(-.44-.37*solar.x,.10-.60*solar.y,.84));
    float moon = length(lunar);
    float disk = 1.-smoothstep(.029,.032,moon);
    if(waterView) {
        disk=(.24+2.9*smoothstep(.06,.38,sparkle))*exp(-length(lunar.xz)*23.-abs(lunar.y)*6.);
    } else if (moon < .032) {
        float limb = sqrt(max(0.,1.-moon*moon*976.56));
        disk *= .62+.32*limb-.13*sin(lunar.x*215.+sin(lunar.y*322.))*limb;
    }
    night += vec3(.65,.78,1.)*(disk+.24*exp(-moon*12.))*smoothstep(0.,1.,moonFade);
    }
    c+=night*(1.-day);
    }
    if(day>0.) {
        float dist=length(d-sun);
        float disc=waterView ? 4.*smoothstep(.035,.31,sparkle)*exp(-12.*dist) :
            1.-smoothstep(.013,.016,dist);
        c+=day*vec3(1.,.80,.55)*disc;
    }
    if (hasTerrain && y < .32) {
        c=c*(1.-rock.a)+rock.rgb;
    } else if (!hasTerrain && y < .255) {
        float top = .04+.207*ridge(u);
        float crags = noise1(u+.06*y,174.)*.023 + noise1(u-.1*y,367.)*.009;
        float snow = smoothstep(.117,.186,top)*smoothstep(top-.063+crags,top-.015+crags,y);
        vec3 peak = mix(vec3(.105,.155,.255),vec3(.57,.68,.78),snow);
        c = mix(c,peak,1.-smoothstep(top-.0015,top+.0015,y));
        float front = .012+.112*ridge(u+.37);
        c = mix(c,vec3(.047,.09,.145)+.16*y,1.-smoothstep(front-.001,front+.001,y));
    }
    return c;
}
vec3 deck(vec2 p) {
    float r = length(p);
    vec2 wood = p*vec2(5.,.55);
    wood.y += floor(wood.x)*.317;
    vec2 seam = abs(fract(wood)-.5);
    float groove = max(smoothstep(.478,.499,seam.x),smoothstep(.496,.5,seam.y));
    float plank = hash(floor(wood));
    float fiber = p.x*195.+plank*31.+sin(p.y*4.+plank*17.)*1.8;
    float grain = plank*.045 + .014*sin(fiber) + .008*sin(2.3*fiber+sin(p.y*10.));
    vec3 c = (vec3(.135,.115,.122)+grain)*(1.-.54*groove);
    c += vec3(.02,.083,.103)*smoothstep(.3,3.,r);
    float shade=smoothstep(.62,1.,length(p/vec2(.84,1.68)));
    c *= 1.-.68*shade;
    // Luz de la luna rasante en las tablas
    float sheen = max(0.,dot(p,vec2(-.46,.89))/max(.01,r));
    c += vec3(.045,.078,.12)*pow(sheen,12.)*smoothstep(.8,3.,r)*(1.-groove);
    float edge = abs(length(p/vec2(.84,1.68))-.96);
    vec3 oak=(vec3(.58,.414,.285)+grain*1.9)*(1.-.48*groove)*(1.-.45*shade);
    c=mix(c,oak,day);
    vec2 offset=p-spillAt;
    c+=spill*(.15-.11*day)*(1.-.52*groove)/(1.+1.2*dot(offset,offset));
    c += (1.-day)*vec3(1.,.59,.23)*(.60*exp(-edge*108.)+.18*exp(-edge*9.));
    return c;
}
void main() {
    day=smoothstep(0.,1.,daylight);
    dawn=4.*day*(1.-day);
    sun=solar;
    if(bakeSky) {
        vec2 uv=gl_FragCoord.xy/vec2(2048.,512.);
        float u=uv.x>.5 ? uv.x-1. : uv.x;
        bool relief=gl_FragCoord.y>=512.;
        if(relief) uv.y=(gl_FragCoord.y-512.)/500.;
        float radius=sqrt(max(0.,1.-uv.y*uv.y));
        vec3 dir=vec3(sin(u*tau)*radius,uv.y,cos(u*tau)*radius);
        if(relief) {
            vec4 rock=hasTerrain ? mountain(dir,u,uv.y,true) : vec4(0.);
            color=vec4(.5*rock.rgb,rock.a);
        } else color=vec4(.5*atmosphere(dir,u),1.);
        return;
    }
    vec3 d = normalize(ray);
    float footprint = 180.*max(length(dFdx(d)),length(dFdy(d)));
    if(dot(d,aperture.xyz)<aperture.w) { color=vec4(0.); return; }
    vec3 c;
    bool background=true;
    if(!meshOn) {
        float t=d.y<-.0001 ? -eye.y/d.y : 1e5;
        vec2 p=eye.xz+t*d.xz;
        background=false;
        // Elliptical hull in world coordinates. Clip the two transverse seats
        // against the same hull, keeping the viewer and horizon stationary.
        vec2 axes=vec2(.84,1.68);
        vec2 o=eye.xz/axes, vHull=d.xz/axes;
        float aa=max(dot(vHull,vHull),1.e-7), bb=dot(o,vHull);
        float disc=bb*bb-aa*(dot(o,o)-1.);
        float wall=(-bb+sqrt(max(0.,disc)))/aa;
        float hWall=eye.y+wall*d.y;
        vec2 side=eye.xz+wall*d.xz;
        float bow=side.y/axes.y;
        float rail=.48+.10*bow*bow*bow*bow;
        float seatT=(eye.y-.34)/max(-d.y,.0001);
        vec2 seat=eye.xz+seatT*d.xz;
        if(d.y<0. && seatT>0. && abs(abs(seat.y)-.94)<.155 && length(seat/axes)<1.) {
            c=deck(seat.yx)*1.32;
            c*=1.-.34*smoothstep(.135,.155,abs(abs(seat.y)-.94));
        } else if(d.y<0. && length(p/axes)<1.) {
            c=deck(p);
        } else if(disc>=0. && wall>0. && hWall>=0. && hWall<rail) {
            float seam=abs(fract(hWall*8.)-.5);
            float grain=.94+.06*sin(hWall*231.+side.y*4.+side.x*8.);
            c=mix(vec3(.093,.067,.056),vec3(.39,.235,.15),day)*grain*
                (.54+.46*smoothstep(0.,rail,hWall))*(1.-.53*smoothstep(.44,.50,seam));
            float rib=abs(fract(side.x*2.8+side.y*1.7)-.5);
            c*=.70+.30*smoothstep(.00,.055,rib);
            c+=spill*.12;
            c=mix(c,vec3(.38,.24,.12)*(.67+.8*day),1.-smoothstep(.01,.04,rail-hWall));
            c+=vec3(.19,.13,.08)*exp(-abs(rail-hWall-.018)*175.);
        } else background=true;
    }
    if(background) {
        float u = dot(d.xz,d.xz) > 1.e-8 ? atan(d.x,d.z)/tau : 0.;
        float lake = d.y < 0. ? 1. : 0.;
        float chop=0.;
        vec3 reflected = vec3(d.x,abs(d.y),d.z);
        if (d.y < 0.) {
            float w = 0.;
            vec2 water = eye.xz + d.xz*((eye.y+.22)/max(.015,-d.y));
            float swell = sin(water.x*1.6+water.y*3.+phase*5.);
            float detail = smoothstep(.045,.26,-d.y);
            w = .006*sin(dot(water,vec2(.42,-.28))+phase*9.+.35*swell)*smoothstep(.018,.085,-d.y);
            // The atlas supplies small irregular surface normals. Keep high
            // frequencies out of the grazing angles where the pixels span metres.
            vec2 uv=water*vec2(.016,.045)+vec2(.011*sin(phase),.018*cos(phase));
            if(hasShore && -d.y>.025) chop=textureLod(shore,vec2(.5001+.4997*fract(uv.x),
                (609.+237.*abs(fract(uv.y)*2.-1.))/848.),0.).b-.5;
            float ripples = (sin(water.y*9.-phase*17.+swell)+chop*4.)*detail;
            reflected.y=abs(reflected.y+w+.014*ripples);
            u+=.00075*swell*smoothstep(.04,.17,-d.y)+.0013*ripples;
            reflected.x+=.012*ripples;
            reflected.z+=.009*swell*detail;
        }
        c = sky(reflected,u,footprint,d.y<0.,chop);
        // Cylindrical shoreline at 180 m. Reflect the eye across the lake plane.
        if (hasShore && d.y < .23 && d.y > -.38) {
            float along = dot(eye.xz,d.xz), horiz = dot(d.xz,d.xz);
            float farT=(sqrt(max(0.,along*along+horiz*(184900.-dot(eye.xz,eye.xz))))-along)/horiz;
            float farH=eye.y+.22+d.y*farT;
            float hillV=abs(farH)/52.;
            if(hillV<1.) {
                vec2 farPos=eye.xz+d.xz*farT;
                float wave=farH<0.?reflected.y+d.y:0.;
                float h=clamp(hillV+wave*farT/52.,0.,1.);
                vec4 forest=textureLod(shore,vec2(atan(farPos.x,farPos.y)/tau+.055*wave,(448.5+159.*h)/848.),0.);
                vec3 haze=vec3(.07,.11,.15)*forest.a*(1.-h);
                haze+=dawn*day*vec3(.13,.036,-.025)*forest.a*smoothstep(.05,.48,h);
                c=c*(1.-forest.a)+forest.rgb*mix(vec3(1.),vec3(2.04,1.97,1.72),day)+haze;
            }
            // Road recedes from the cabins into the valley (185–420 m).
            if(abs(u)<.082 && abs(d.y)<.13) {
                float radius=mix(185.,420.,smoothstep(.01,.075,abs(d.y)));
                float roadT=(sqrt(max(0.,along*along+horiz*(radius*radius-dot(eye.xz,eye.xz))))-along)/horiz;
                float height=eye.y+.22+d.y*roadT;
                float warp=height<0.?reflected.y+d.y:0.;
                float row=(abs(height)/radius+warp)*2016.;
                if(row>=0. && row<239.) {
                    vec2 pt=eye.xz+d.xz*roadT;
                    vec2 uv=vec2(.125+atan(pt.x,pt.y)/tau+.055*warp,(608.5+row)/848.);
                    float off=smoothstep(.13,.81,day);
                    vec4 lane=textureLod(shore,uv+vec2(off>=1.?.25:0.,0.),0.);
                    if(off>0. && off<1.) lane=mix(lane,textureLod(shore,uv+vec2(.25,0.),0.),off);
                    lane.rgb+=dawn*day*vec3(.13,.036,-.025)*lane.a*smoothstep(10.,130.,row);
                    c=c*(1.-lane.a)+lane.rgb;
                }
            }
            float dist = (sqrt(max(0.,along*along+horiz*(32400.-dot(eye.xz,eye.xz))))-along)/horiz;
            vec2 pos = eye.xz + d.xz*dist;
            float level = eye.y+.22+d.y*dist;
            lake = smoothstep(0.,.28,-level);
            float bend = level < 0. ? reflected.y+d.y : 0.;
            float v = max(0.,abs(level)+bend*dist)/15.;
            if (v < 1.) {
                float az = atan(pos.x,pos.y)/tau + (level < 0. ? .055*bend : 0.);
                float row=.5+223.*v;
                float daylightMix=smoothstep(.13,.81,day);
                vec4 bank;
                if(daylightMix>=1.) bank=textureLod(shore,vec2(az,(row+224.)/848.),0.);
                else {
                    bank=textureLod(shore,vec2(az,row/848.),0.);
                    if(daylightMix>0.) bank=mix(bank,textureLod(shore,vec2(az,(row+224.)/848.),0.),daylightMix);
                }
                float mist=.21*exp(-v*4.);
                c=c*(1.-bank.a)+bank.rgb+mist*bank.a*vec3(.34,.57,.73);
                c *= 1.-bank.a*.27*smoothstep(0.,1.5,-level);
            }
        }
        if(lake>0.) {
            float incidence=clamp(-d.y+.08*chop,0.,1.);
            float grazing=1.-incidence;
            float fresnel=.15+.75*grazing*grazing*grazing;
            vec3 deep=mix(vec3(.012,.038,.056),vec3(.023,.194,.205),day);
            deep*=1.+.54*chop;
            c=mix(c,mix(deep,c,fresnel),lake);
            // Reflejo de luz después de teñir el agua. Un panel negro no oscurece el lago.
            if((centers[0].w>0. || centers[1].w>0.) && d.y<-.035) {
                // (las ondas mueven la imagen de la ventana bastante menos que el cielo: si no, no se reconoce)
                vec3 calm=mix(vec3(d.x,abs(d.y),d.z),reflected,.25);
                vec3 lit=echoWater(c,calm,centers[0],sizes[0],echoRight[0],echoUp[0],mirror0);
                lit=echoWater(lit,calm,centers[1],sizes[1],echoRight[1],echoUp[1],mirror1);
                c=mix(c,lit,lake*(.48+.52*fresnel));
            }
        }
    }
    c = clamp(c,0.,1.);
    c = soften(c);
    color = vec4(linearOutput ? c*c : c,1.);
})";
        GLuint v = compileShader(GL_VERTEX_SHADER, vs), f = compileShader(GL_FRAGMENT_SHADER, withSoft(fs,"uniform bool bakeSky").c_str());
        a.program = glCreateProgram();
        glAttachShader(a.program,v); glAttachShader(a.program,f);
        glLinkProgram(a.program);
        glDeleteShader(v); glDeleteShader(f);
        GLint ok = 0;
        glGetProgramiv(a.program, GL_LINK_STATUS, &ok);
        if (!ok) {
            glDeleteProgram(a.program); a.program = 0; a.failed = true;
            LOGE("Aurora: no se pudo enlazar el programa");
            return false;
        }
        // Precomputed relief. Keep procedural fallback for missing assets.
        auto loadStrip = [&](const char *path, int height, GLuint &texture, int width=6144) {
            AAsset *file = AAssetManager_open(app.android->activity->assetManager,path,AASSET_MODE_BUFFER);
            if (!file) return;
            const void *data = AAsset_getBuffer(file);
            if (data && AAsset_getLength(file)==width*height*4) {
                glActiveTexture(GL_TEXTURE0);
                glGenTextures(1,&texture);
                glBindTexture(GL_TEXTURE_2D,texture);
                glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,data);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            }
            AAsset_close(file);
        };
        loadStrip("panos/aurora.rgba",320,a.terrain);
        loadStrip("panos/shore.rgba",848,a.shore);
        loadStrip("panos/aurora_light.rgba",1792,a.lighting,2048);
        glUseProgram(a.program);
        a.lightKeys=glGetUniformLocation(a.program,"lightKeys");
        glUniform1i(glGetUniformLocation(a.program,"lightAtlas"),5);
        glUniform1i(glGetUniformLocation(a.program,"bakedLight"),a.lighting!=0);
        glUniform1i(glGetUniformLocation(a.program,"terrain"),0);
        glUniform1i(glGetUniformLocation(a.program,"hasTerrain"),a.terrain!=0);
        glUniform1i(glGetUniformLocation(a.program,"shore"),1);
        glUniform1i(glGetUniformLocation(a.program,"hasShore"),a.shore!=0);
        a.eye = glGetUniformLocation(a.program,"eye");
        a.basis = glGetUniformLocation(a.program,"basis");
        a.tan = glGetUniformLocation(a.program,"tangents");
        a.moon = glGetUniformLocation(a.program,"moonFade");
        a.solar = glGetUniformLocation(a.program,"solar");
        a.daylight = glGetUniformLocation(a.program,"daylight");
        a.centers=glGetUniformLocation(a.program,"centers[0]");
        a.echoRight=glGetUniformLocation(a.program,"echoRight[0]");
        a.echoUp=glGetUniformLocation(a.program,"echoUp[0]");
        a.sizes=glGetUniformLocation(a.program,"sizes[0]");
        glUniform1i(glGetUniformLocation(a.program,"mirror0"),2);
        glUniform1i(glGetUniformLocation(a.program,"mirror1"),3);
        a.meshOn=glGetUniformLocation(a.program,"meshOn");
        a.aperture=glGetUniformLocation(a.program,"aperture");
        a.spill=glGetUniformLocation(a.program,"spill");
        a.spillAt=glGetUniformLocation(a.program,"spillAt");
        a.bake=glGetUniformLocation(a.program,"bakeSky");
        a.useSky=glGetUniformLocation(a.program,"cachedSky");
        glUniform1i(glGetUniformLocation(a.program,"skyAtlas"),4);
        a.phase = glGetUniformLocation(a.program,"phase");
        a.linear = glGetUniformLocation(a.program,"linearOutput");
    }
    const auto &p = view.pose.position;
    const float fx = app.fwd[0], fz = app.fwd[2];
    const float x = p.x-app.anc[0], z = p.z-app.anc[2];
    float m[9]; quatToMat(view.pose.orientation,m);
    for (int i=0; i<9; i+=3) {
        const float rx = m[i], rz = m[i+2];
        m[i] = -fz*rx + fx*rz;
        m[i+2] = fx*rx + fz*rz;
    }
    // El bote y las islas ya escribieron profundidad. El fondo solo llena huecos.
    glDisable(GL_BLEND);
    if(boat) {
        glEnable(GL_DEPTH_TEST); glDepthFunc(GL_EQUAL); glDepthMask(GL_FALSE);
    } else {
        glDisable(GL_DEPTH_TEST); glDepthMask(GL_TRUE);
        glClearDepthf(1); glClear(GL_DEPTH_BUFFER_BIT);
    }
    glUseProgram(a.program);
    auroraLight(app);
    glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D,a.skyTex);
    glUniform1i(a.bake,0);
    glUniform1i(a.useSky,a.skyAt>=0 && a.skyMinute==app.clock.value && !app.envSwitchStart);
    glUniform1i(a.meshOn,boat);
    for(int i=0;i<2;i++) {
        auto &e=a.echo[i];
        const bool reflect=e.tex && !g_inGameNow && !g_saver.load() && g_lakeEcho.load();
        if(!reflect) { glUniform4f(a.centers+i,0,0,0,0); continue; }
        glActiveTexture(GL_TEXTURE2+i); glBindTexture(GL_TEXTURE_2D,e.tex);
        glUniform4f(a.centers+i,e.pos[0],e.pos[1],e.pos[2],reflect?e.pos[3]:0.f);
        glUniform2fv(a.sizes+i,1,e.size);
        {
            glUniform3fv(a.echoRight+i,1,e.right);
            glUniform3fv(a.echoUp+i,1,e.up);
        }
    }
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,a.shore);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,a.terrain);
    glUniformMatrix3fv(a.basis,1,GL_FALSE,m);
    glUniform4f(a.tan,tanf(view.fov.angleLeft),tanf(view.fov.angleRight),tanf(view.fov.angleDown),tanf(view.fov.angleUp));
    glUniform3f(a.eye,-fz*x+fx*z,std::max(.05f,p.y+(app.stageSpace?0.f:1.6f)),fx*x+fz*z);
    glUniform1f(a.moon,app.moonFade);
    glUniform1f(a.daylight,app.daylight);
    glUniform3fv(a.solar,1,app.solar);
    landscapeAperture(app,a.aperture);
    glUniform3fv(a.spill,1,app.spill);
    glUniform2fv(a.spillAt,1,app.spillAt);
    glUniform1f(a.phase,float(app.waterTime*(2.*M_PI/96000.)));
    glUniform1i(a.linear,app.srgb);
    glBindVertexArray(app.vao); glDrawArrays(GL_TRIANGLES,0,3); glBindVertexArray(0);
    if(boat) {
        glDepthMask(GL_TRUE); glDepthFunc(GL_LESS); glDisable(GL_DEPTH_TEST);
    }
    glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_2D,0);
    glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D,0);
    glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D,0);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D,0);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,0);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,0);
    return true;
}

// Called before the eye framebuffers are bound. Fall back to live shading
// during clock scrubbing and on devices without a renderable atlas.
static void prepareAuroraSky(App &app) {
    auto &a=app.aurora;
    if(!a.program || a.skyDisabled || app.clock.elapsed<190) return;
    const float phase=float(app.waterTime*(2.*M_PI/96000.));
    if(a.skyAt>=0 && a.skyMinute==app.clock.value &&
       (a.skyPhase==phase || app.environmentMs-a.skyAt<140.)) return;
    glActiveTexture(GL_TEXTURE4);
    if(!a.skyTex) {
        glGenTextures(1,&a.skyTex);
        glBindTexture(GL_TEXTURE_2D,a.skyTex);
        glTexStorage2D(GL_TEXTURE_2D,1,GL_RGB10_A2,2048,672);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1,&a.skyFbo);
        glBindFramebuffer(GL_FRAMEBUFFER,a.skyFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,a.skyTex,0);
        if(!a.skyFbo || !a.skyTex || glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) {
            glBindFramebuffer(GL_FRAMEBUFFER,0);
            glDeleteFramebuffers(1,&a.skyFbo);
            glDeleteTextures(1,&a.skyTex);
            a.skyTex=a.skyFbo=0;
            a.skyDisabled=true;
            glActiveTexture(GL_TEXTURE0);
            return;
        }
    } else glBindFramebuffer(GL_FRAMEBUFFER,a.skyFbo);
    glBindTexture(GL_TEXTURE_2D,0);
    glViewport(0,0,2048,672);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST);
    glUseProgram(a.program);
    auroraLight(app);
    // One shared reference for the distant range, never a stale left/right eye.
    const float x=app.headPos[0]-app.anc[0], z=app.headPos[2]-app.anc[2];
    const float fx=app.fwd[0], fz=app.fwd[2];
    glUniform3f(a.eye,-fz*x+fx*z,std::max(.05f,app.headPos[1]+(app.stageSpace?0.f:1.6f)),fx*x+fz*z);
    glUniform1i(a.bake,1); glUniform1i(a.useSky,0);
    glUniform1f(a.daylight,app.daylight);
    glUniform3fv(a.solar,1,app.solar);
    glUniform1f(a.phase,phase);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,a.shore);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,a.terrain);
    g_gtSkyBake.begin();
    glBindVertexArray(app.vao); glDrawArrays(GL_TRIANGLES,0,3); glBindVertexArray(0);
    g_gtSkyBake.end();
    glUniform1i(a.bake,0);
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    a.skyAt=app.environmentMs; a.skyMinute=app.clock.value; a.skyPhase=phase;
}
