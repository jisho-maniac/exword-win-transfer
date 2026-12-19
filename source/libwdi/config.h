/* config.h - manual config for llvm-mingw cross build (WinUSB only) */
#pragma once

#define WDK_DIR "/home/hatch/workspace/exword/windows-transfer/wdk"
#define WDF_VER 1011
#define COINSTALLER_DIR "wdf"
#define X64_DIR "x64"

#define OPT_M32
#define OPT_M64


#define INCLUDE_DEBUG_LOGGING
#define ENABLE_LOGGING 1
