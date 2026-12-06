add_rules("mode.debug", "mode.release")

add_requires("glfw", "glad", "glm", "embree", "nlohmann_json", "tinyobjloader")
add_requires("openvdb v13.0.0", {configs = {print = false}})
if not is_plat("macosx") then
    add_requires("openimagedenoise v2.5.0", {alias = "oidn", configs = {cpu = true, filter_rt = true, shared = true}})
end
add_rules("plugin.compile_commands.autoupdate", {outputdir = "../.vscode"})
set_languages("c++23")

-- Headless compute dependencies (shared by interactive HoRenderer and headless HoBench).
local function add_core_dependencies()
    add_packages("glm", "embree", "nlohmann_json", "tinyobjloader", "openvdb")
    if is_plat("macosx") then
        local oidn = os.getenv("OIDN_ROOT") or (is_arch("arm64") and "/opt/homebrew" or "/usr/local") .. "/opt/open-image-denoise"
        add_includedirs(path.join(oidn, "include"))
        add_linkdirs(path.join(oidn, "lib"))
        add_rpathdirs(path.join(oidn, "lib"))
        add_links("OpenImageDenoise", "z")
    else
        add_packages("oidn")
    end

    on_load(function (target)
        if target:is_plat("macosx") then
            -- xmake packages such as Embree/TBB use @rpath on macOS.
            local package_linkdirs = target:get_from("linkdirs", "package::*")
            if package_linkdirs then
                for _, linkdirs in ipairs(package_linkdirs) do
                    for _, linkdir in ipairs(table.wrap(linkdirs)) do
                        target:add("rpathdirs", linkdir)
                    end
                end
            end
        end
    end)

    if is_plat("windows") then
        add_cxflags("/openmp:llvm")
    elseif is_plat("macosx") then
        -- Apple Clang needs the LLVM OpenMP runtime explicitly enabled.
        add_cxflags("-Xpreprocessor", "-fopenmp")
        add_links("omp")

        local libomp_prefix = os.getenv("LIBOMP_PREFIX")
        if not libomp_prefix or not os.isdir(libomp_prefix .. "/include") then
            if os.isdir("/opt/homebrew/opt/libomp/include") then
                libomp_prefix = "/opt/homebrew/opt/libomp"
            elseif os.isdir("/usr/local/opt/libomp/include") then
                libomp_prefix = "/usr/local/opt/libomp"
            end
        end

        if libomp_prefix and os.isdir(libomp_prefix .. "/include") and os.isdir(libomp_prefix .. "/lib") then
            add_includedirs(libomp_prefix .. "/include")
            add_linkdirs(libomp_prefix .. "/lib")
        end
    end
end

local function add_window_dependencies()
    add_packages("glfw", "glad")
    if is_plat("macosx") then
        add_defines("GL_SILENCE_DEPRECATION")
        add_frameworks("Cocoa", "IOKit", "OpenGL")
    end
end

target("HoRenderer")
    set_kind("binary")
    set_symbols("debug")
    set_strip("all")
    add_files("src/*.cpp",
              "src/Core/*.cpp",
              "src/Common/*.cpp")

    add_headerfiles("src/Core/*.hpp",
                    "src/Common/*.hpp",
                    "src/Common/*.h")

    add_core_dependencies()
    add_window_dependencies()

-- Headless benchmark and image-regression check: xmake build HoBench && xmake run HoBench
target("HoBench")
    set_kind("binary")
    set_default(false)
    set_symbols("debug")
    add_includedirs("src")
    add_files("bench/Benchmark.cpp",
              "src/Core/*.cpp",
              "src/Common/*.cpp")
    remove_files("src/Core/Renderer.cpp",
                 "src/Core/RenderPass.cpp",
                 "src/Core/Shader.cpp")
    add_core_dependencies()
