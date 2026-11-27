// Motor de widgets de VRmin: cada widget es un script chico de JavaScript (QuickJS) que arma su pantalla con las piezas
// de VRmin (column, row, label, text, number, bar, button…). Acá no se dibuja nada: el script devuelve un árbol (JSON)
// y la parte Java lo dibuja con el estilo de VRmin. Todo se llama desde un solo hilo.
#pragma once
#include <functional>
#include <string>

namespace wgt {

/// Lo que el motor le avisa a la app: un widget cambió lo que muestra (árbol en JSON), escribió algo o falló
struct Host {
    std::function<void(int id, const std::string &tree)> show;
    std::function<void(int id, const std::string &msg)> log;
};
void setHost(const Host &h);

/// Arranca un widget con su código. `granted`: los permisos que el usuario aprobó (JSON, ej. ["battery","perf"]).
/// Devuelve false (y el motivo en err) si el código no corre.
bool start(int id, const std::string &source, const std::string &granted, std::string &err);
void stop(int id);
void stopAll();

/// Lo que el widget dijo de sí mismo con widget({...}) (JSON; "{}" si nada)
std::string meta(int id);

/// Datos del sistema para todos los widgets (JSON: {"battery":{…},"perf":{…},"mac":{…}}). Cada widget solo ve las
/// partes que tiene permitidas.
void setData(const std::string &json);

/// Corre lo que toca (every/after) en todos los widgets (llamarlo seguido, por ejemplo cada 250 ms)
void tick();

/// Tocaron un botón de un widget (el número de acción viene en el árbol)
void tap(int id, int action);

}  // namespace wgt
