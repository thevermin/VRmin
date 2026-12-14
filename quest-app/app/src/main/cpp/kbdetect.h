// VRmin OS: encuentra teclados y notebooks en la imagen de las cámaras de VRmin (NanoDet-Plus, entrenado con COCO:
// «keyboard» y «laptop»; corre con ncnn en el procesador, en su propio hilo). Va aparte de main.cpp: ncnn se compila sin
// RTTI ni excepciones y eso no tiene que tocar al resto de la app.
#pragma once
#include <android/asset_manager.h>
#include <cstdint>
#include <functional>
#include <vector>

struct KbBox {
    int kind;                  // 0 teclado · 1 notebook
    float score;
    float x1, y1, x2, y2;      // en la imagen que se le pasó, de 0 a 1 (y para abajo)
};

/// Carga el modelo (de los assets). false si no se pudo.
bool kbDetectLoad(AAssetManager *am);
/// Busca en una imagen RGBA cuadrada de lado kbDetectSize(), en otro hilo; al terminar llama a done (desde ese hilo) con
/// lo encontrado y cuánto tardó (ms). false si todavía está con la anterior.
bool kbDetectStart(std::vector<uint8_t> &&rgba, std::function<void(const std::vector<KbBox> &, double)> done);
int kbDetectSize();
