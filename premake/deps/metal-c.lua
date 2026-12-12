-- metal-c -- thin C bindings for Metal / Foundation / QuartzCore over the
-- Objective-C runtime (no .m files). Static library used by the engine's Metal
-- backend; macOS only, so nothing is declared on other targets.
-- Consumers call metal_c_use() for the include dir; final executables link the
-- library + frameworks through link_engine().
METAL_C_ROOT = DEPS_EXTERN .. "/metal-c"

function metal_c_use()
    if os.target() ~= "macosx" then return end
    includedirs { METAL_C_ROOT .. "/include" }
end

if os.target() == "macosx" then
    project "metal-c"
        kind "StaticLib"
        language "C"
        set_output("static")

        files {
            METAL_C_ROOT .. "/src/*.c",
            METAL_C_ROOT .. "/src/*.h",
            METAL_C_ROOT .. "/include/metal-c/*.h",
        }
        includedirs {
            METAL_C_ROOT .. "/include",
            METAL_C_ROOT .. "/src",
        }
        cdialect "gnu11"   -- -std=gnu11
end
