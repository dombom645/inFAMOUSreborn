AMD FidelityFX Super Resolution 1.0 (spatial upscaling: EASU + RCAS), MIT (see license.txt).

ps3recomp: ffx_a.h, ffx_fsr1.h and license.txt are unmodified from github.com/GPUOpen-Effects/FidelityFX-FSR
at commit a21ffb8f6c13233ba336352bdff293894c706575. fsr1_cs.hlsl (ps3recomp's) holds the two compute passes;
fsr1_cs.h is its compiled form, used by libs/video/rsx_dlss.cpp. After a change, run build_shaders.cmd.
