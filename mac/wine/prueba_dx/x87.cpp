// Cuentas con decimales como las de los juegos viejos (x87): cuánto tardan, y si dan lo que tienen que dar
#include <windows.h>
#include <math.h>
#include <stdio.h>
int main() {
  volatile float m[16] = {.9f, .1f, 0, 0, -.1f, .9f, .1f, 0, 0, -.1f, .9f, 0, 1, 2, 3, 1}; float x = 1, y = 2, z = 3; double suma = 0;
  LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
  for (int i = 0; i < 20000000; i++) {
    float nx = x * m[0] + y * m[4] + z * m[8] + m[12], ny = x * m[1] + y * m[5] + z * m[9] + m[13], nz = x * m[2] + y * m[6] + z * m[10] + m[14];
    float l = 1 / sqrtf(nx * nx + ny * ny + nz * nz); x = nx * l; y = ny * l; z = nz * l; suma += x + y + z;
  }
  QueryPerformanceCounter(&b);
  printf("X87 %.2f segundos, suma %.4f\n", (double)(b.QuadPart - a.QuadPart) / f.QuadPart, suma);
}
