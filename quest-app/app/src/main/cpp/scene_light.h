#pragma once
#include <string>
#include <vector>
// La luz del momento (sol, luna, colores del aire) es la misma para todo el paisaje: se calcula una vez cuando cambia la hora
// y los shaders la reciben hecha. Antes se rehacía en cada vértice de cada ojo: en la Cueva, 220 mil veces por cuadro.
// source: el GLSL con «flat out vec3 …» / «flat out vec4 …» y la función lights().
struct SceneLight {
    struct Value { std::string name; int size,at; };
    std::vector<Value> values;
    std::vector<float> data;
    GLuint prog=0,buffer=0,vao=0; float minute=-1; int total=0;
    // Las mismas variables, declaradas como uniform para los demás shaders
    static std::string uniforms(const char *source,const char *precision="highp") {
        std::string out; parse(source,[&](const std::string &name,int size) { out+=std::string("uniform ")+precision+" vec"+std::to_string(size)+" "+name+";\n"; });
        return out;
    }
    template<class F> static void parse(const std::string &s,F use) {
        for(size_t i=0;(i=s.find("flat out vec",i))!=std::string::npos;) {
            i+=12; const int size=s[i++]-'0'; std::string name;
            for(;;i++) { const char c=s[i]; if(c==','||c==';') { use(name,size); name.clear(); if(c==';') break; } else if(c!=' ') name+=c; }
        }
    }
    bool build(const char *source) {
        parse(source,[&](const std::string &name,int size) { values.push_back({name,size,total}); total+=size; });
        const std::string v=std::string("#version 300 es\n")+source+"void main(){lights();gl_Position=vec4(0.,0.,0.,1.);gl_PointSize=1.;}";
        GLuint a=compileShader(GL_VERTEX_SHADER,v.c_str()),b=compileShader(GL_FRAGMENT_SHADER,"#version 300 es\nprecision mediump float;out vec4 c;void main(){c=vec4(0.);}");
        prog=glCreateProgram(); glAttachShader(prog,a); glAttachShader(prog,b);
        std::vector<const char *> names; for(auto &x:values) names.push_back(x.name.c_str());
        glTransformFeedbackVaryings(prog,GLsizei(names.size()),names.data(),GL_INTERLEAVED_ATTRIBS);
        glLinkProgram(prog); glDeleteShader(a); glDeleteShader(b);
        GLint ok=0; glGetProgramiv(prog,GL_LINK_STATUS,&ok);
        if(!ok) { glDeleteProgram(prog); prog=0; LOGE("La luz del paisaje: no se pudo enlazar"); return false; }
        glGenBuffers(1,&buffer); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER,buffer); glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER,total*4,nullptr,GL_DYNAMIC_READ); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER,0);
        glGenVertexArrays(1,&vao); data.assign(total,0.f);
        return true;
    }
    void update(float now) {
        if(now==minute || !prog) return;
        glUseProgram(prog); glUniform1f(glGetUniformLocation(prog,"minute"),now);
        glBindVertexArray(vao); glEnable(GL_RASTERIZER_DISCARD);
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER,0,buffer);
        glBeginTransformFeedback(GL_POINTS); glDrawArrays(GL_POINTS,0,1); glEndTransformFeedback();
        if(const void *p=glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER,0,total*4,GL_MAP_READ_BIT)) { memcpy(data.data(),p,total*4); glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER); minute=now; }
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER,0,0); glDisable(GL_RASTERIZER_DISCARD); glBindVertexArray(0);
    }
    float at(const char *name,int i) const { for(auto &x:values) if(x.name==name) return data[x.at+i]; return 0; }
    void set(GLuint q) const {   // (con el programa ya en uso)
        for(auto &x:values) { const GLint at=glGetUniformLocation(q,x.name.c_str()); if(at<0) continue; if(x.size==3) glUniform3fv(at,1,&data[x.at]); else glUniform4fv(at,1,&data[x.at]); }
    }
};
