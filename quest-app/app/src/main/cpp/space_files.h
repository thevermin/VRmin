#pragma once
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
// Un archivo de un paisaje: del APK si vino adentro, y si no, del que se bajó (Panos.java lo deja en files/panos).
struct SpaceFile {
    const uint8_t *data=nullptr; size_t size=0;
    SpaceFile(App &app,const char *name) {
        const std::string path=std::string("panos/")+name;
        asset=AAssetManager_open(app.android->activity->assetManager,path.c_str(),AASSET_MODE_BUFFER);
        if(asset) { data=static_cast<const uint8_t *>(AAsset_getBuffer(asset)); size=data?size_t(AAsset_getLength(asset)):0; return; }
        const int fd=open((std::string(app.android->activity->internalDataPath)+"/"+path).c_str(),O_RDONLY|O_CLOEXEC);
        struct stat st{};
        if(fd>=0 && !fstat(fd,&st) && st.st_size>0) {
            void *at=mmap(nullptr,size_t(st.st_size),PROT_READ,MAP_PRIVATE,fd,0);
            if(at!=MAP_FAILED) { mapped=at; data=static_cast<const uint8_t *>(at); size=size_t(st.st_size); }
        }
        if(fd>=0) ::close(fd);
    }
    ~SpaceFile() { if(asset) AAsset_close(asset); if(mapped) munmap(mapped,size); }
    SpaceFile(const SpaceFile &)=delete; SpaceFile &operator=(const SpaceFile &)=delete;
private:
    AAsset *asset=nullptr; void *mapped=nullptr;
};
