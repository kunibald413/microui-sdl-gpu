# microui-sdl-gpu

backend and demo for [microui](https://github.com/rxi/microui) using the [SDL3 GPU API](https://wiki.libsdl.org/SDL3/CategoryGPU).

## Build and Run

Tested on Windows using the **MSYS2 UCRT64** terminal:

```bash
git clone --recurse-submodules https://github.com/kunibald413/microui-sdl-gpu.git
cd microui-sdl-gpu
./run.sh   # build, and run
```


## Project Structure

main stuff:
- `src/main.c`
- `src/renderer.c` / `src/renderer.h`

usef as refernce:
- `reference/renderer_gl.c` 

## shaders


1. Grab a prebuilt `shadercross` binary from the [nightly builds](https://nightly.link/libsdl-org/SDL_shadercross/workflows/main/main) or [GitHub Actions artifacts](https://github.com/libsdl-org/SDL_shadercross/actions).

2. Run the helper script:

```bash
cd shaders
python compile_shaders.py
```

## Credits

- [SDL](https://github.com/libsdl-org/SDL)
- [SDL_gpu_examples](https://github.com/TheSpydog/SDL_gpu_examples)
- [SDL_shadercross](https://github.com/libsdl-org/SDL_shadercross)
- [microui](https://github.com/rxi/microui)
- [RmlUi](https://github.com/mikke89/RmlUi/commit/e4af4b1b9f00622240f6cd6bd3c3d85db9ed7ef9#diff-806f135227862d74ad2ff2dbf2f80f0170326eb2eb9a0d6b2c1bd11363178c3b)
