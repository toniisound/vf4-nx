# vf4-nx — Virtua Fighter 4 Final Tuned (Ver. B) para Nintendo Switch (deko3d)

Port a Switch (.nro, libnx + deko3d) de
https://github.com/djanice1980/VF4-Final-Tuned-Rev-B-Recomp (commit fijado en
`UPSTREAM_COMMIT`), clonado en `upstream/`. Autor: Toniisound. Responde en español.

## Cómo funciona upstream (lo que importa para el port)
- El builder (Python) lee el set MAME del usuario (`gds-0036f.chd` + `vf4tuned.zip`),
  saca `data/VF41_S.BIN` (imagen DIMM cifrada, 240 MiB) y `data/dimm.key`, descifra
  `main.bin`/`test.bin` y los **traduce a C** (`translator/translate.py`, 6.632 + 2.120
  rutinas, prefijos `gen` y `gen_test`) + tablas (`tools/make_tables.py`).
- La traducción **debe hacerse en el PC desde el set del usuario**: `tools/prepare.py`
  hace solo esos pasos (sin compilar) y deja todo en `build/`. Nunca distribuir el .nro
  ni `build/` (contienen el código del juego).
- `runtime/machine`, `cpu`, `native`, `sound` = hardware Naomi 2 (SH-4, ELAN/PowerVR,
  AICA + ARM7). **No dependen de SDL.** `runtime/host/game_machine.c` es la frontera
  limpia (ver `game_machine.h`): `game_machine_init(NULL, "VF41_S.BIN", "dimm.key", 1, frame_fn)`,
  `game_machine_run()` en un hilo con **64 MiB de pila**, `frame_fn` una vez por vblank
  (rellena `game_input`, recibe el `rgb` software 640x480x3, debe **marcar el ritmo** de
  60 Hz: retorna cuando toca el frame), `game_machine_audio()` 44.100 Hz estéreo s16.
- Todo lo demás de `runtime/host` (main.c, SDL_GPU, menú, launcher, Steam, red, ray
  tracing, DX12) es **SDL3/PC y NO se porta**: se reescribe en `source/`.
- Render GPU upstream: `view.c` entrega `view_gpu_frame` (view.h) a `gpu_render.c`
  (SDL_GPU, shaders GLSL 450 en `runtime/host/shaders`, con SSBOs). Ese es el contrato
  que hay que reimplementar con deko3d (shaders con `uam`, GLSL 460).

## Base del esqueleto (compila con devkitA64 desde el 2026-11-26)
- `patches/0001-switch-host.patch` (se aplica con `tools/apply_patches.sh`):
  - `mem.c`: en `__SWITCH__` las áreas de RAM son `memalign` planas (como la ruta Windows:
    solo tabla de páginas, sin mmap/memfd).
  - `hw_cart.c`: sin mapeo de fichero en Switch (la imagen llega por `hw_cart_init_memory`).
  - `view.c`, `dimm_image.c`: 3 núcleos en Switch (sysconf no vale).
  - `sh4.c`, `sh4rt.h`: `FP_HERE` con restricción `"+w"` en AArch64 (la `"+x"` de x86 no compila).
- `source/compat/xmmintrin.h` + `sse_compat.c`: **emulación de MXCSR sobre FPCR/FPSR**.
  Upstream emula los flags de la FPU del SH-4 leyendo MXCSR tras cada instrucción
  (`x & 0x1c` = ZE/OE/UE, bit 5 = inexacto). Mapeo: IOC→IE, IDC→DE, DZC→ZE, OFC→OE,
  UFC→UE, IXC→PE; RC→RMode; FTZ|DAZ→FZ. FPCR solo se escribe si cambia (caro en A57).
  Verificado con clang `--target=aarch64` que mem.c, sh4.c, sh4rt_fpu.c, dispatch.c,
  hle_cull.c, view.c, game_machine.c, aica.c, arm7.c, rt_native.c compilan.
- `Makefile` no recursivo (flags de upstream: `-O3 -ffp-contract=off -fno-strict-aliasing`,
  **nunca quitar -ffp-contract=off**: GCC fusiona FMA por defecto y cambia resultados).
- `tools/prepare.py`, `shaders/blit_*.glsl`, `source/nx_video.c` (deko3d M1: textura
  640x480 escalada a 960x720 centrada), `source/nx_audio.c` (audren, voz a 44.100 Hz),
  `source/nx_input.h`.

## M1 (arrancar y ver el juego con el picture software) — compilado el 2026-11-26
Hecho:
- `source/nx_input.c`: jugador 1 = No1+Handheld, jugador 2 = No2, mapeo PS2 de upstream
  (Y guard, X/B punch, A kick, L P+G, R P+K, ZL P+K+G, ZR K+G, + start, - coin, cruceta + stick).
  + y - juntos 1 s = test (mientras se mantengan), L3+R3 = service, + - L R = salir.
  Ambos hilos leen los mandos bajo un mutex (`nx_input_poll` en la máquina, `nx_input_quit_asked` en el principal).
- `source/main.c`: log en `sdmc:/switch/vf4-nx/vf4-nx.log`; en modo applet avisa por consola y sale;
  hilo máquina (64 MiB, core 1, prio 0x2C): cards(1)/region(0 Japón)/init/backup_put(FREE_PLAY)/
  network(OFF)/run. Red con backup vacío: como upstream (`net_first`: al crear el juego su registro
  de ajustes, `game_machine_restart(FREE_PLAY, NET_OFF)` una vez). Backup cada 600 vblanks si cambió
  y al salir (`backup.bin.tmp` + rename; un fichero que no es backup no se sobrescribe).
  Ritmo: 1/60 s con `armGetSystemTick`, resincroniza si va >4 frames tarde; durante `booting`
  (hasta WARNING.DISP, vblank 5.832) sin ritmo, como upstream. Cada 600 vblanks el log da los
  **ms/frame de la máquina** (media y máximo), las resincronizaciones y el audio en cola (paso 4).
- `source/nx_stubs.c`: `popen`/`pclose` (solo los usa la captura de vídeo a ffmpeg de view.c).
  No hizo falta nada más: los sockets no entran en la build.
- `nx_video.c`: la textura empieza en negro (antes, basura hasta la primera imagen).
- Build: `python3 -I tools/prepare.py --set ".../Roms/VF4"` (set en
  la carpeta del set en el PC), luego `make -j16`:
  **sin avisos**, 3 min en /mnt/c, `vf4-nx.nro` de 36 MB. Exportar antes `env -u CC -u CXX -u LDFLAGS
  -u CFLAGS -u CMAKE_SYSROOT -u CPPFLAGS` (el perfil de WSL carga otro toolchain).
- `tools/run_eden.sh [seg]`: copia nro + build/data a la SD de Eden, lo ejecuta y enseña el log.
  No arranca si ya hay un Eden abierto (otras sesiones lo usan).

Medido en Eden (2026-11-26; Eden es JIT en PC, **no** vale como medida de la consola, solo orientativo):
- Arranca, llega a WARNING, ADVERTISE y la demo. Arranque ~7,6 ms/frame; demo 17,8 ms;
  combates de la demo **34 ms/frame incluso con every=4** => el coste es la máquina
  (SH-4 traducido + sonido + TA), no el rasterizado. Upstream: 2,3-3,1 ms en PC.
- Imagen invertida en vertical: con `OriginUpperLeft` NDC +1 queda arriba; arreglado en
  `shaders/blit_vsh.glsl` (vUV.y = 1 - p.y). Pendiente de confirmar a ojo.
- `view.c` (parche): los trabajadores del pool se fijan a los núcleos 2 y 0
  (`svcSetThreadCoreMask`); libnx ponía todos los pthreads en el núcleo 0. En Eden no cambió nada.
- `user/settings.txt`: `every=N` (salto de frames 1-4). **Sin boost ni overclock**: el usuario
  gestiona los relojes con sys-clk (quitado el 2026-11-26; no volver a añadirlo).
- `-` solo mantenido 3 s: muestra/oculta "FPS nn.n" arriba a la izquierda de la imagen (vblanks de la
  máquina por segundo real; `nx_video_overlay`, fuente 5x7 a 2x dibujada en `pic` en la CPU).
- `tools/run_eden.sh`: la captura de pantalla con PowerShell no sirve (sale el escritorio).

Medido en consola real (2026-11-26, v0.1.0 con boost 1785 MHz y render CPU): arranque 8,3 ms/frame;
demo 9-16 ms; combates de la demo **34-41 ms/frame** (máx. 116) => ~25 fps.

## Optimización (2026-11-26, v0.2.0) — pendiente de medir en consola
Herramientas (en `settings.txt`): `profile=N` (perfilador por muestreo del hilo máquina desde el
vblank N: `source/nx_prof.c` pausa el hilo ~1000/s con svcSetThreadActivity + svcGetThreadContext3;
`python3 -I tools/profile.py profile.txt build/vf4-nx.elf` lo simboliza; offsets desde `_start`,
`__start__` es absoluto), `hash=1` (game_machine_hash cada 600 vblanks: la máquina es determinista,
**dos builds deben dar los mismos hashes**; referencia Eden sin backup: vb600 93cb11c93930f6b4,
vb3600 4e6b6b0167f37700, vb4200 727b966cb866bbe4), `shot=N` (PPM de los vblanks N..N+2: software
`shot_cpu_*`, GPU `shot_gpu_*`, pantalla `shot_screen_*`). `tools/run_eden.sh` admite
`CLEAN=1 SETTINGS="hash=1 ..." LOG_OUT=fichero`. En Eden la captura de pantalla funciona así.
Hecho (hashes idénticos a la referencia en todos los casos):
- **FPU sin FPSR** (`patches/0002-speed.patch`, sh4rt.h): fadd/fsub/fmul/fdiv/fsqrt/fmac/float en
  simple calculan el flag de inexacto en software, exacto con double (producto exacto; suma exacta si
  exponentes a ≤28; TwoSum para fmac solo en RN); cualquier caso raro rehace por hardware. compat
  xmmintrin.h sin `__thread` (con `-mtp=soft` cada TLS era una llamada: 2 por instrucción FPU).
- `-include source/compat/vf4nx_hidden.h` (visibilidad oculta: sin GOT en mem_page, rt_code_changed,
  disp_flags...), `-fno-math-errno`, `-fomit-frame-pointer`.
- **M2 hecho: renderizador GPU** `source/nx_gpu.c` (gpu_render.c en deko3d: fondo, listas
  opacas/punch-through con stencil, volúmenes de sombra, translúcidos, pases a textura (agua),
  luces en el vertex shader). Shaders `shaders/{scene,volume,rect}_vsh.glsl`,
  `{scene,background,constant}_fsh.glsl` (uam; NDC_Y=1: con OriginUpperLeft NDC +1 es arriba,
  verificado con captura). Imagen GPU vs software: diferencia media 2,25/255. Escala `scale=0` auto
  (dock 2 = 1280x960, portátil 1). Sincronía simple: dkQueueWaitIdle al empezar cada present.
- Conversión RGB->RGBA del modo CPU fuera del hilo máquina (NEON, staging con caché).
- Contador FPS = textura pequeña dibujada encima (ambos modos); `fps=1` lo enciende al arrancar.
- **Sin overclock** (el usuario usa sys-clk).
Perfil en Eden del hilo máquina en combate: con render CPU ~70% era el rasterizador (raster,
render_started, strip_job_item); con GPU: SH-4 traducido 33%, AICA 11,5% + ARM7 10,6%, geometría
de view.c ~22%, espera ~5%. Eden: 36 -> ~23 ms/frame (orientativo).
Ideas siguientes (con perfil de consola): ARM7 pasa ~60% en 3 bucles de barrido de tablas del driver
(pc 0xa14-0xa2c, 0x71dc/0x74c8-0x74d0, 0x9e4-0x9fc; no son esperas: acelerarlos exige emular cada
bucle con su cuenta exacta de instrucciones); evitar la doble copia del frame (machine->paquete->GPU).

## Fallo en consola de la v0.2.0 (2026-11-27) — v0.2.1 de diagnóstico, pendiente de probar
- Consola, sin backup, GPU, `profile=` puesto: log hasta "vblank 226: settings record made" y error
  2359-0001 (0x367 = módulo 359 deko3d, DkResult_Fail) en el **hilo principal**:
  nx_video_present -> dkQueueAcquireImage -> RaiseError -> diagAbort (crash report en
  `Escritorio\logs\vf4`). El hilo máquina estaba sano (arm7_run). La pila tenía
  "FPS 14.1" (arranque lento en consola: Eden 11-14 ms/frame).
  Probable: la GPU (canal) en error/colgada -> nwindowDequeueBuffer falla. Eden no lo reproduce:
  con libdeko3dd, `gpucheck=1`, `scale=1`, sin backup, 6.100 vblanks sin un aviso; hashes = referencia.
- v0.2.1: `dm.cbDebug` (errores de deko3d al log, sin abortar; `nx_video_present` devuelve -1 y el
  juego se cierra guardando backup, con `dkQueueIsInErrorState` y el último frame: `nx_gpu_last`),
  `gpucheck=1` (nx_gpu.c, check_frame: índices de vértices/estados/luces/volúmenes, texturas y mips
  dentro del arena), `make debug` -> `vf4-nx-debug.nro` (libdeko3dd; `make dist` copia los dos),
  primeras estadísticas a los 120 vblanks, coste del perfilador por muestra en el log,
  `NRO=` en `tools/run_eden.sh`. Paquete `../vf4-nx-0.2.1.tar.gz`.
- Consola con 0.2.1 (gpucheck=1): **"queue in its error state: yes"** => fallo real de la GPU
  (Eden no lo emula). Último frame: vblank 539 (el primero del GPU: Eden empieza a dibujar en 537),
  972 vértices, 1 estado, 1 draw, 1 volumen (3 esquinas), sin luces; gpucheck sin avisos.
  Descartado: scratch de shaders (todos 0 en el dksh), uso de la API (libdeko3dd limpio en Eden).
- `gpustage=1` (nx_gpu.c, `feat`): por etapas de 120 frames dibujados: fondo; + geometría opaca con
  constant_fsh; + scene_fsh sin texturas (tex_w=0); + texturas; + sombras; + translúcidos. El log
  dice cada etapa al empezar: la última que sale antes de "the GPU failed" es la culpable.
  Carpeta lista para la SD en `Escritorio\vf4-nx-0.2.1-SD` (settings gpustage=1, fps=1).
- Resultado 1ª ronda: etapas 1-5 bien, falla en el primer frame de la 6 (translúcidos). Pero ese
  frame tiene 1 solo draw y es translúcido => en 2-5 no se dibujó ningún triángulo de escena: solo
  fondo y sombras están probados. 2ª ronda (etapas nuevas, translúcidos incluidos desde la 2):
  1 fondo+sombras; 2 + geometría (ambas listas) con constant_fsh; 3 + scene_fsh sin texturas;
  4 + texturas; 5 + blending (todo). El log da también el primer frame de cada etapa (draw 0:
  lista, profundidad, blend, textura del estado 0).
- Resultado 2ª ronda: etapa 2 (triángulos con constant_fsh: scene_vsh + fetch de vértices) **bien**;
  etapa 3 (scene_fsh sin texturas) **falla en su primer frame**. El frame: 1 draw translúcido, 972
  vértices, estado 0 con textura 8x1024, profundidad 4, blend 4/5.
- 3ª ronda (60 frames por etapa, `stage_tab` en nx_gpu.c, shaders `shaders/test{ubo,tex,tx,st}_fsh.glsl`
  con los bindings de scene_fsh): fondo+sombras; + triángulos color fijo; testubo (tabla de niebla,
  componente con índice dinámico); testtex (texelFetch de t_pass0 = t_none); testtx (SSBO arena
  64 MiB); testst (SSBO estados en fd); scene_fsh sin texturas; + texturas; + blending.
  En Eden pasan las 9.
- Resultado 3ª ronda: las 4 pruebas (testubo/tex/tx/st) **bien** en consola; scene_fsh sin texturas
  **falla**. => no son los recursos, es el código de scene_fsh (¿instrucción de uam que el GM20B
  rechaza?). 4ª ronda: `STEP n` en scene_fsh.glsl (el Makefile genera `scene_s<n>_fsh.dksh` con sed):
  1 hasta derivadas, 2 hasta discard del clip, 3 hasta colores, 4 hasta fin del bloque texturizado
  (no se ejecuta), 5 hasta alpha test, 6 todo menos el bloque texturizado. Etapas en stage_tab
  (sh_test[4..9]); no probado en Eden (ocupado).
- Resultado 4ª ronda: STEP 4 bien, **STEP 5 falla**: la única diferencia es
  `if (list == 1u && ia < fu.p0.y) discard;` **después del bloque texturizado** (ni se ejecuta:
  el frame es translúcido). El discard del clip, antes del bloque, va bien (STEP 2).
  **Arreglo**: sin ese discard; alpha test de la GPU para la lista punch-through
  (`DkColorState.alphaCompareOp = Gequal` en set_color con list == 1,
  `dkCmdBufSetAlphaRef((alpha_ref - 0.5) / 255)` por escena); el shader saca para list 1 el alfa
  de antes de la niebla (`alpha_test`). **Regla: no poner discard tras el bloque texturizado de
  scene_fsh.** Eden: hashes = referencia; GPU vs CPU en combate (gpu 4301 = cpu 4302, misma escena)
  0,48/255 de media, 98 píxeles >48. Quitados los shaders de prueba y STEP; `gpustage` queda con
  5 etapas (fondo; triángulos color fijo; scene_fsh sin texturas; + texturas; todo).
  Pendiente: confirmar en consola (settings solo `fps=1`).

## v0.3.0 (2026-12-10): upstream 0.5.23 -> 0.5.42-dev+ (58a69d1)
- 96 commits. Traductor, `runtime/cpu`, `vf4build/naomi.py` y `make_tables.py` **sin cambios**: build/gen
  y build/tables valen (no hace falta prepare.py). Los dos parches aplican limpios (0001 antes de 0002).
  Para actualizar: `git -C upstream checkout -- . && rm upstream/.vf4nx-patched && git -C upstream
  checkout --detach <commit> && sh tools/apply_patches.sh`, y `UPSTREAM_COMMIT`.
- Nuevos en machine: hle_locale (textos en inglés, Shun Di), hle_room (probador del launcher: no se usa),
  hle_music, hle_cull detail; entran solos por el wildcard. view_gpu_draw tiene `strip`; el frame trae
  rt_jobs/rt_verts/rt_xf/mv (anulados en hold()).
- Shaders portados desde los nuevos de upstream (mismas transformaciones: sin sets, bindings por etapa,
  std140, NDC_Y): colores con perspectiva y fracciones (sección 95), luces nuevas (offset/over, brillo
  sección 98), recorte de sprites con escala > 1 (104), trilineal en dos pasadas (106), dFdxFine, VU de
  8 floats (jit = 0). Alpha test punch-through: el shader saca 0/1 (`ia >= alpha_ref`, exacto con
  fracciones) y la GPU compara con 0,5 (sigue sin discard tras el bloque texturizado).
- Ajustes nuevos: `language=english` (game_machine_language), `detail=low` (game_machine_detail).
- Eden: hashes **iguales a la referencia antigua** (japonés, detail full); GPU vs CPU nuevo (gpu 4301 =
  cpu 4302) 0,28/255, 98 píxeles >48. Con english+low los hashes cambian desde vb2400 (esperado) y la
  demo baja de ~27 a ~21 ms/frame. Carpeta SD `Escritorio\vf4-nx-0.3.0-SD`, paquete
  `../vf4-nx-0.3.0.tar.gz`. Pendiente: probar en consola (sobre todo el alpha test nuevo).

## v0.3.1 (2026-12-10): menú R3 + resolución dinámica (como doa2u-nx, ~/proyectos/doa2u-nx
switch/src/d3d_backend_gl.cpp: quickMenu*, stepDynamicResolution)
- `source/nx_menu.[ch]`: R3 del jugador 1 (sin L3: L3+R3 sigue siendo service) abre/cierra; filas
  GRAPHICS (Dynamic, o fija 960/720/648/576/504/480/432/360) y FPS; con el menú abierto el jugador 1
  no llega al juego. Al cerrar, main.c (`settings_save`, hilo principal) reescribe settings.txt
  cambiando solo las líneas `resolution`/`scale`/`fps`. `- 3 s` alterna nx_menu_fps.
- Ajuste `resolution=dynamic|H` (por defecto dynamic); `scale=N` antiguo => 480*N.
- nx_gpu.c: `nx_gpu_draw(cmd, height, ...)` a cualquier altura (escala no entera; los shaders lo
  admiten); timestamps `dkCmdBufReportCounter(DkCounter_Timestamp)` antes y después de la escena
  -> `nx_gpu_busy`. **En Eden los timestamps dan ~0 ms** (la dinámica sube a 720 y se queda): solo
  la consola da el tiempo real.
- nx_video.c: `height_now` (fija, o dinámica con las constantes de doa2u: ventana 50 ms, baja si
  >12 ms a la altura que se prevé <10 ms, sube si la siguiente cabe 2 s, 0,1 s de asentamiento;
  pasos 360..720, empieza en 576); panel del menú (textura MENU_W x MENU_H, slot D_MENU=3, a 2x en
  el centro); fuente 5x7 propia con letras (no copiar la de doa2u: GPL).
- Eden: hashes = referencia (vb600, vb3600); panel verificado con captura (build temporal con el
  menú forzado abierto). Carpeta SD `Escritorio\vf4-nx-0.3.1-SD`, paquete
  `../vf4-nx-0.3.1.tar.gz`. Pendiente: consola (tiempos de GPU reales, alpha test de 0.3.0).

## v0.3.2 (2026-12-10): el fallo de GPU en consola era uam (dual issue), no el discard
- Consola con 0.3.1: **mismo fallo** que 0.2.x (canal en error en el primer frame de escena, vblank 539):
  el arreglo del alpha test nunca fue la causa (los STEP solo movían el código de sitio).
- Desensamblado con envydis (envytools compilado a mano: `gcc -Iinclude envydis/*.c util/*.c easm/*.c`,
  `envydis -m gm107 -i -w x.raw`; `uam -r x.raw` saca el código sin SPH): el uam de devkitPro emparejaba
  ~90 instrucciones para dual issue (stall 0); la primera pareja era la `ipa constant` de **v_state**, el
  índice de las cargas `ldg` de `st[]`. En consola una ipa/tex emitida segunda en pareja puede dar un
  registro viejo (descubierto en gtav-nx) => dirección basura => fallo de MMU => canal en error. Eden no lo emula.
- Arreglo: uam de renut_nx_ultimate_base + `tools/uam_dfdy.patch` (como gtav-nx). `tools/build_uam.sh`
  lo compila en `build/uam/b/uam` y el Makefile lo prefiere (o `UAM=...`; con el de devkitPro avisa).
  Esta build se hizo con `UAM=~/proyectos/gtav-nx/build/uam-renut/b/uam`. Sin parejas (solo el relleno tras exit).
- Bug de uam (los dos): `fu.fog[i >> 2][i & 3u]` hace `and -16` a la dirección y siempre lee `.x`.
  scene_fsh coge el uvec4 y elige el componente con ternarios. **No indexar componentes de un vector de UBO
  con índice dinámico.**
- Eden: hashes = referencia (vb600, 3600, 4200); GPU 4301 vs CPU 4302: 0,23/255, 58 píxeles >48 (antes 0,28/98).
  Carpeta SD `Escritorio\vf4-nx-0.3.2-SD` (settings `fps=1`), paquete `../vf4-nx-0.3.2.tar.gz`.
  Pendiente: consola.

## v0.4.0 (2026-12-10): optimización del hilo máquina (consola 0.3.2: 28 ms/frame en la demo, OC máximo)
- Consola 0.3.2: funciona; arranque 11 ms/frame, demo **28-29 ms** (~35 fps); GPU 12-16 ms a 504-720 líneas
  (a 360 a veces 12 ms: parte no depende de la resolución, sin investigar). Límite = CPU.
- `patches/0003-speed-async.patch` (view.c/h, dispatch.c/h, hle_waits.c, aica.c/h, arm7.c, rt_core.c):
  - **Geometría asíncrona** (view.c): en render_started con GPU, `scene_draw` hace en el hilo máquina lo que lee
    del chip (registros, tex_get, bg_plane, machine_frame) y `scene_tail` (strip_job, orden, gpu_export ->
    nx_gpu_submit) va a un hilo propio en el **núcleo 2** (`va_*`). `va_wait()` al empezar el siguiente render
    y en view_close/stats/picture/program_changed; `scene_open` no reutiliza `va_scene`; el `tex_flush` se
    aplaza al siguiente render. Ajuste `async=0` = como antes. Pool: trabajadores a prioridad 0x2E.
  - **nx_gpu_draw coge el paquete más antiguo** (FIFO): con async los frames llegan con retraso variable y
    "el más nuevo" tiraba 2 de cada 3 en Eden. Un tercero sustituye al más viejo de dos (submit).
  - **ARM7**: `fast_scan`, vueltas completas de los 3 barridos del driver (0xa14, 0x71dc/0x74c8, 0x9e4) en C,
    con registros/flags/cuenta exactos (código comprobado palabra a palabra; la vuelta que sale y la que corta
    el presupuesto, el intérprete). Eran ~62 % de sus instrucciones. `cond_ok` por tabla.
  - **DSP de la AICA**: `dsp_plan` (vida del acumulador: pasos sin efectos y con acc no leído no se ejecutan;
    VF4 usa 112 de 128) y pasos precompilados (`struct dop`). Solo cambia la estadística `saturated`.
  - `rt_call`/`rt_jump`: caché directa de 4096 (dirección, tabla) -> rutina. `routine_holds` en hle_waits.
  - **`aica_hash()`**: muestras generadas + RAM de sonido; `hash=1` lo da junto al de la máquina (que no
    cubre el sonido). Referencia Eden sin backup: vb600 sound 3f0bb59f5e8b6d40, vb3600 6a905ef696feedbe,
    vb6600 4185701aea9ee109.
- Eden: hashes de máquina y sonido = referencia; imagen GPU idéntica píxel a píxel a la síncrona. Perfil del
  hilo máquina (demo): geometría fuera (~27 %), ARM7 13,6 -> 9,5 %, rt_call 2,6 -> 0,8 %. Eden no sirve para
  ms/frame absolutos (16-21 con el mismo código).
- Ideas pendientes: el SH-4 traducido es ya ~50 % (probar -O2 en gen por la caché de instrucciones del A57,
  solo medible en consola); render_started (tex_sum de cada textura cada render) ~1,8 %; memmove ~2 % sin
  localizar; tiempo de GPU a 360 líneas.
  Carpeta SD `Escritorio\vf4-nx-0.4.0-SD`, paquete `../vf4-nx-0.4.0.tar.gz`. Pendiente: consola.

## Después
- M2 hecho (ver arriba). Falta: panorámico (`game_machine_wide`/`game_machine_cull`), volúmenes de
  la lista translúcida (upstream tampoco), framebuffer 1080p en dock.
- M3: menú propio (pausa con +/- largo), ajustes en sdmc:/switch/vf4-nx/user/settings.txt,
  tarjetas VF.NET, panorámico (`game_machine_wide`/`game_machine_cull`).
- Fuera de alcance: launcher, Steam, actualizaciones, ray tracing, DX12, juego en red PC.

## Riesgos de exactitud
- NaN por defecto y flag de underflow difieren entre x86 y AArch64; comparar con
  `upstream/tests/lockstep` / hashes (`game_machine_hash`) contra una build Linux.

## Reglas del usuario
- README de cada proyecto termina con la sección de donaciones (Ko-fi/PayPal toniisound).
- Al entregar una versión, dar siempre los comandos paso a paso para descomprimir,
  compilar y copiar a la SD.
