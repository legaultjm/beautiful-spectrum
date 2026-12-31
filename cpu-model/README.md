# Separation on the processor (optional)

The display separates stems on the graphics chip. This is the earlier model, [StemgenRT](https://github.com/sweetspotsoundsystem/StemgenRT-5.8), for anyone who wants the picture closer to the sound or has no NVIDIA graphics chip. The installer doesn't use it.

| | Graphics chip (default) | Processor |
|---|---|---|
| Picture is late by | about 0.2 s | about 15 ms |
| Right colors, clean stereo / simulated room | 86% / 77% | 72% / 65% |
| Stems | 4, or 6 with guitar and piano | 4 |
| Uses | the Orin's graphics chip | three processor cores |

**The model's weights are for noncommercial use only** (CC BY-NC-SA 4.0). The build script downloads them.

```bash
bash cpu-model/build.sh
sudo systemctl disable --now spectrum-big      # only one of the two may run
sudo build/cpu_model cpu-model/native/network.dat cpu-model/native/head.dat --rt
```

`--rt` pins it to cores 3–5 and needs `sudo`. Leave it out on a PC. Go back with `sudo systemctl enable --now spectrum-big`.

The program takes the place of `engine/big_model.py` and uses the same shared memory, so the engine doesn't change. Test it with `python3 tests/run.py --cpu-model`. `bench_orin.cpp` times the model and `separate.cpp` separates a file. As its own program it has not been timed on the Orin yet; built into an earlier version of the engine, it took 1.8 ms for each 2.9 ms of sound.
