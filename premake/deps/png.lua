-- libpng (1.6.37) -- explicit source list, not a glob.
-- pnglibconf.h is checked in alongside the HPL2/extern/png sources.
project "png"
    kind "StaticLib"
    language "C"
    set_output("static")

    local png_dir = DEPS_SOURCES .. "/png/"
    local names = {
        "png", "pngerror", "pngget", "pngmem", "pngpread", "pngread", "pngrio",
        "pngrtran", "pngrutil", "pngset", "pngtrans", "pngwio", "pngwrite",
        "pngwtran", "pngwutil",
    }
    for _, n in ipairs(names) do files { png_dir .. n .. ".c" } end

    includedirs { DEPS_SOURCES .. "/png", DEPS_EXTERN .. "/zlib" }
    links { "zlib" }

    filter "system:linux"
        includedirs { CONFIG_DIR .. "/linux/zlib" }
    filter "system:macosx"
        includedirs { CONFIG_DIR .. "/linux/zlib" }
        -- libpng auto-enables its NEON filters on arm64, but the vendored tree
        -- has no arm/ sources; use the portable C code.
        defines { "PNG_ARM_NEON_OPT=0" }
    filter "system:windows"
        includedirs { CONFIG_DIR .. "/windows/zlib" }
        disablewarnings { "4267", "4244", "4018", "4996" }
    filter {}
