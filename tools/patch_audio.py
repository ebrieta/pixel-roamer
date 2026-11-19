"""Prepare preset data and apply the version-checked Helix memory patch before building."""
from pathlib import Path
import runpy
Import("env")
runpy.run_path(str(Path(env.subst("$PROJECT_DIR"))/"tools/preset_banks.py"), run_name="__main__")
root=Path(env.subst("$PROJECT_LIBDEPS_DIR"))/env.subst("$PIOENV")/"ESP8266Audio"/"src"/"libhelix-aac"
for name,old,new in [
    ("aaccommon.h", "#ifndef ESP8266\n  #define AAC_ENABLE_SBR 1", "#if !defined(ESP8266) && !defined(ROAMER_AAC_NO_SBR)\n  #define AAC_ENABLE_SBR 1"),
    ("aacdec.h", "#if defined(HELIX_FEATURE_AUDIO_CODEC_AAC_SBR)", "#if defined(HELIX_FEATURE_AUDIO_CODEC_AAC_SBR) && !defined(ROAMER_AAC_NO_SBR)")]:
    path=root/name
    if not path.exists():
        raise RuntimeError("Install pinned ESP8266Audio 1.9.9 dependencies before building")
    text=path.read_text()
    if new not in text:
        if old not in text:raise RuntimeError("Unrecognized Helix header: "+str(path))
        path.write_text(text.replace(old,new,1))
