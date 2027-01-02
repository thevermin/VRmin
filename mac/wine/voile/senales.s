// El arreglo del motor Linux de Voile v26.3.0-28 (engine/fexdarwin-run) que vrchat.py pone al preparar VRChat.
//
// Qué pasaba: el motor traduce dos «pop» (o «push») seguidos a una sola instrucción ARM, pero en su tabla deja las dos:
//     pop rdi -> ldp rdi, rsi, [rsp], #16
//     pop rsi -> (nada: misma dirección ARM que la instrucción que sigue)
// Una señal a un hilo (Easy Anti-Cheat y el recolector de Unity los suspenden así) se entrega solo en el borde de una
// instrucción de x86, y IsHostPCAtGuestInstructionBoundary devolvía la PRIMERA que coincide: «pop rsi», ya hecho. Al
// volver se repetía, la pila quedaba corrida 8 bytes y el «ret» saltaba a un dato: VRChat se cerraba al abrirse.
//
// Qué hace ahora: si en esa dirección ARM empiezan instrucciones de x86 distintas, no es un borde seguro y devuelve
// false. El motor ya reintenta la señal cada milisegundo, así que se entrega en la instrucción siguiente.
//
// Reemplaza la función entera (224 bytes, en 0xa45d4). Mismos argumentos: x1 = hilo, x2 = dirección ARM, x3 = *RIP.
// Para rearmar los bytes de PATCH en vrchat.py:
//     clang --target=aarch64-linux-gnu -c senales.s -o s.o && llvm-objcopy -O binary -j .text s.o s.bin
  mov x15,#0
  ldr x8,[x1]
  ldr x8,[x8]
  cbz x8, end
  ldr w9,[x8]
  add x10,x8,x9
  sub x12,x2,x8
  ldr x9,[x10]
  cmp x12,x9
  b.hs end
  mov w0,#0
  ldr w11,[x10,#0x18]
  cbz w11, end
  ldr x9,[x10,#8]
  ldr w12,[x10,#0x1c]
  add x10,x10,x12
loop:
  ldrb w13,[x10]
  tbnz w13,#7,1f
  lsr w14,w13,#4
  ubfiz x12,x13,#2,#4
  add x12,x12,#4
  add w13,w14,#1
  mov w14,#1
  b 4f
1: cmp w13,#0xc0
  b.hs 2f
  ldrsb x12,[x10,#1]
  lsl x12,x12,#2
  sbfx x13,x13,#0,#6
  mov w14,#2
  b 4f
2: b.ne 3f
  ldursw x12,[x10,#1]
  ldursw x13,[x10,#5]
  mov w14,#9
  b 4f
3: ldur x12,[x10,#1]
  ldur x13,[x10,#9]
  mov w14,#17
4: add x9,x13,x9
  add x8,x12,x8
  add x10,x10,x14
  cmp x8,x2
  b.hi end
  str x9,[x3]
  mov x15,x8
  cmp x12,#0
  csel w0,w0,wzr,eq
  ccmp x13,#0,#4,eq
  csinc w0,w0,wzr,eq
  subs w11,w11,#1
  b.ne loop
end:
  cmp x15,x2
  ccmp w0,#0,#0,eq
  cset w0,eq
  ret
