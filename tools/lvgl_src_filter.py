"""PlatformIO pre-build script: leaves the parts of LVGL this project can't use out of the build.

LVGL is about 600 source files, and every one of them is compiled even when
include/lv_conf.h switches its feature off (the file is then empty, but its
headers still have to be parsed), plus ThorVG, the glTF loader and the other
GPU/OS back ends, which are large and unused. Skipping them cuts the first
build of a PlatformIO environment (and every rebuild after a change of
lv_conf.h or the build flags) a lot.

The skipped parts are listed in EXCLUDED below. If something here is switched
on in lv_conf.h, or LVGL starts using it internally, the link fails with an
undefined reference to a function of the skipped directory: remove that
directory from the list.

Set `-D LVGL_FULL_BUILD` to compile everything again (a quick way to check
whether the list is the cause of a problem).
"""

import re

Import("env")  # noqa: F821 - provided by SCons

# Regular expressions on the path below lvgl/src/.
EXCLUDED = [
    r"libs/",  # ThorVG, glTF, FreeType glue, ...
    r"drivers/",  # SDL, Wayland, X11, display and OS drivers
    r"others/",  # snapshot, monkey, fragment, ... (all off in lv_conf.h)
    r"debugging/",  # profiler, test helpers
    r"draw/(vg_lite|nanovg|nema_gfx|nxp|sifli|renesas|eve|espressif|opengles|dma2d|sdl|snapshot)/",
    r"widgets/(?!label/|image/)",  # only the label and image widgets are on
    r"stdlib/(?!builtin/)[^/]+/",  # LV_STDLIB_BUILTIN is used
    r"font/(freetype|font_manager|imgfont)/",
    r"font/lv_font_(?!dejavu_16_persian_hebrew)[a-z0-9_]+\.c$",  # built-in fonts, replaced by src/fonts
    r"themes/(default|simple|mono)/",  # LV_USE_THEME_* are off
    r"layouts/(flex|grid)/",  # LV_USE_FLEX / LV_USE_GRID are off
]
EXCLUDED_RE = re.compile("^(?:" + "|".join(EXCLUDED) + ")")


def skip_unused(node):
    # The source file, not its object in the build folder (which has no src/ level).
    path = node.srcnode().get_path().replace("\\", "/")
    marker = "/lvgl/src/"
    if marker not in path:
        return node
    if EXCLUDED_RE.match(path.split(marker, 1)[1]):
        return None
    return node


build_flags = " ".join(env.get("BUILD_FLAGS", []))  # noqa: F821
if "LVGL_FULL_BUILD" not in build_flags:
    env.AddBuildMiddleware(skip_unused, "*/lvgl/src/*")  # noqa: F821
