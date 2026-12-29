includes("external/commonlibf4")

for _, name in ipairs({"commonlibf4", "commonlib-shared", "dearmoddingui-api", "api-header-checks"}) do
    target(name, function()
        set_group("CommonLibF4")
    end)
end

target("example-plugin", function()
    set_enabled(false)
end)

set_xmakever("3.0.0")
set_project("MediaFramework")
set_version("0.1.0")
set_languages("c++23")
set_arch("x64")
add_rules("mode.debug", "mode.release")

add_requires("directxtex", "minhook")
add_requires("ffmpeg 7.1", {configs = {shared = true, ffmpeg = false, gpl = false}})

rule("deploy.fallout")
    after_build(function(target)
        import("core.base.option")

        local gamepath = os.getenv("Fallout4Path")
        if not gamepath or gamepath == "" or option.get("dry-run") then
            return
        end

        local datadir = path.join(gamepath, "Data")
        assert(os.isdir(datadir), "Fallout4Path must point to a game directory containing Data")
        local destination = path.join(datadir, "F4SE", "Plugins")
        if target:is_binary() or target:name() == "FFmpegRuntime" then
            destination = path.join(destination, "MediaFramework_Decoders")
        end
        os.mkdir(destination)

        local files
        if target:name() == "FFmpegRuntime" then
            local package = assert(target:pkg("ffmpeg"), "FFmpeg package is missing")
            files = os.files(path.join(package:installdir(), "bin", "*.dll"))
            assert(#files > 0, "No FFmpeg runtime DLLs are available to deploy")
            for index, file in ipairs(files) do
                files[index] = path.join(target:targetdir(), path.filename(file))
            end
        else
            files = {target:targetfile()}
            if is_mode("debug") then
                table.insert(files, target:symbolfile())
            end
        end

        local function deploy(file, output)
            assert(os.isfile(file), "Missing deployment file: " .. file)
            if not os.isfile(output) or hash.sha256(file) ~= hash.sha256(output) then
                print("Copying %s to %s", path.filename(file), path.directory(output))
                os.cp(file, output)
            end
        end

        for _, file in ipairs(files) do
            deploy(file, path.join(destination, path.filename(file)))
        end

        -- Scripts, ESP and SWF files; every plugin depends on MediaFramework
        if target:name() == "MediaFramework" then
            local sourcedir = path.join(os.projectdir(), "Data")
            for _, file in ipairs(os.files(path.join(sourcedir, "**"))) do
                deploy(file, path.join(datadir, path.relative(file, sourcedir)))
            end

            -- Folders the plugins read media from; you add the media files yourself
            for _, folder in ipairs({
                "MediaFramework_Media/MediaLoadScreens/MediaLoadScreens_GlobalVideos",
                "MediaFramework_Media/MediaLoadScreens/ALR_Video",
                "MediaFramework_Media/VideoOverlay"
            }) do
                os.mkdir(path.join(destination, folder))
            end
        end
    end)

target("LibsxeProbe")
    set_group("Probes")
    set_default(false)
    set_version("0.1.0")
    set_values("commonlib.plugin.install", false)
    add_rules("commonlibf4.plugin", {
        name = "LibsxeProbe",
        author = "MediaFramework",
        description = "Scratch integration probe"
    })
    add_files("xmake/probe.cpp")

target("MediaFramework")
    set_kind("shared")
    add_rules("win.sdk.resource", "deploy.fallout")
    add_deps("commonlibf4")
    add_packages("directxtex", "minhook")
    add_syslinks("xinput9_1_0")
    add_defines("MEDIAFRAMEWORK_EXPORTS")
    add_files("MediaFramework/src/**.cpp")
    add_headerfiles("MediaFramework/src/**.h",
                    "MediaFramework/header/**.h",
                    "MediaFramework/include/**.h",
                    {install = false})
    add_configfiles("xmake/Version.h.in", "xmake/version.rc.in")
    set_configdir("$(builddir)/generated/MediaFramework")
    add_headerfiles("$(builddir)/generated/MediaFramework/Version.h", {install = false})
    set_configvar("MF_PROJECT", "MediaFramework")
    set_configvar("MF_MAJOR", "0")
    set_configvar("MF_MINOR", "1")
    set_configvar("MF_PATCH", "0")
    add_files("$(builddir)/generated/MediaFramework/version.rc", {always_added = true})
    add_includedirs("$(builddir)/generated/MediaFramework", "MediaFramework/src",
                    "MediaFramework/header", "MediaFramework/include", "Shared")
    set_pcxxheader("MediaFramework/header/PCH.h")

for _, name in ipairs({"DynamicTextures", "MediaLoadScreens", "VideoOverlay"}) do
    target(name, function()
        local dir = "Plugins/" .. name
        local generated = "$(builddir)/generated/" .. name
        set_kind("shared")
        set_group("Plugins")
        add_rules("win.sdk.resource", "deploy.fallout")
        add_deps("MediaFramework", "commonlibf4")
        add_files(dir .. "/src/**.cpp")
        add_headerfiles(dir .. "/src/**.h",
                        dir .. "/header/**.h",
                        dir .. "/include/**.h",
                        {install = false})
        add_configfiles("xmake/Version.h.in", "xmake/version.rc.in")
        set_configdir(generated)
        add_headerfiles(generated .. "/Version.h", {install = false})
        set_configvar("MF_PROJECT", name)
        set_configvar("MF_MAJOR", "0")
        set_configvar("MF_MINOR", "1")
        set_configvar("MF_PATCH", "0")
        add_files(generated .. "/version.rc", {always_added = true})
        if name == "MediaLoadScreens" then
            add_defines("MEDIALOADSCREENS_EXPORTS")
        end

        add_includedirs(generated, dir .. "/src", dir .. "/header",
                        dir .. "/include", "MediaFramework/include", "Shared")
        set_pcxxheader(dir .. "/header/PCH.h")
    end)
end

target("FFmpegRuntime")
    set_kind("phony")
    set_default(false)
    set_group("Decoders")
    set_targetdir("$(builddir)/$(plat)/$(arch)/$(mode)/MediaFramework_Decoders")
    add_rules("deploy.fallout")
    add_packages("ffmpeg")
    on_build(function(target)
        local package = assert(target:pkg("ffmpeg"), "FFmpeg package is missing")
        local dlls = os.files(path.join(package:installdir(), "bin", "*.dll"))
        assert(#dlls > 0, "FFmpeg runtime DLLs are missing")
        os.mkdir(target:targetdir())
        for _, dll in ipairs(dlls) do
            os.cp(dll, target:targetdir())
        end
    end)

for _, name in ipairs({"AudioDecoder", "VideoDecoder"}) do
    target(name, function()
        local generated = "$(builddir)/generated/" .. name
        set_kind("binary")
        set_group("Decoders")
        set_targetdir("$(builddir)/$(plat)/$(arch)/$(mode)/MediaFramework_Decoders")
        add_rules("win.sdk.resource", "deploy.fallout")
        add_deps("FFmpegRuntime")
        add_packages("ffmpeg")
        add_syslinks("ole32", "shell32")
        add_files(name .. "/src/**.cpp")
        add_headerfiles(name .. "/src/**.h",
                        name .. "/header/**.h",
                        {install = false})
        add_configfiles("xmake/decoder/Version.h.in", "xmake/version.rc.in")
        set_configdir(generated)
        add_headerfiles(generated .. "/Version.h", {install = false})
        set_configvar("MF_PROJECT", name)
        set_configvar("MF_MAJOR", "0")
        set_configvar("MF_MINOR", "1")
        set_configvar("MF_PATCH", "0")
        add_files(generated .. "/version.rc", {always_added = true})
        add_includedirs(generated, name .. "/src", name .. "/header", "Shared")
        set_pcxxheader(name .. "/header/pch.h")
    end)
end
