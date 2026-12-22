includes("lib/commonlibsf")

set_project("OSF Identity")
set_version("1.1.0")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")
add_rules("plugin.vsxmake.autoupdate")

-- Structural JSON parsing and string decoding for preset readers.
add_requires("glaze v7.0.2")

option("test_fixtures", function()
    set_default(false)
    set_showmenu(true)
    set_description("Install companion smoke fixtures for live testing")
end)

option("recovery_tests", function()
    set_default(false)
    set_description("Inject controlled appearance failures in the private debug build")
end)

target("OSF Identity")
    add_rules("commonlibsf.plugin", {
        name = "OSF Identity",
        author = "ozooma10",
        description = "Runtime NPC appearance distribution",
        email = "ozooma10@protonmail.com",
        -- Relies on engine internals, so SFSE must refuse any other game version.
        options = { layout_dependent = false }
    })

    add_files(
        "src/main.cpp",
        "src/Util/*.cpp",
        "src/Config/*.cpp",
        "src/Runtime/*.cpp",
        "src/UI/*.cpp",
        "src/Integration/*.cpp"
    )
    add_headerfiles("src/**.h", "sdk/*.h")
    add_includedirs("src", "sdk")
    set_pcxxheader("src/pch.h")


    add_packages("glaze")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")

    before_build(function(target)
        os.execv("python", { "-B", path.join(os.projectdir(), "tools", "build-manager-menu.py"), target:targetdir() })
    end)

    if is_mode("debug") and has_config("recovery_tests") then
        add_defines("OSF_IDENTITY_RECOVERY")
        set_targetdir("$(builddir)/recovery")
        add_installfiles(
            "$(builddir)/recovery/OSFIdentityManagerMenu.swf",
            "$(builddir)/recovery/OSFIdentityManagerMenu_LRG.swf",
            { prefixdir = "Interface" }
        )
    else
        add_installfiles(
            "$(builddir)/$(plat)/$(arch)/$(mode)/OSFIdentityManagerMenu.swf",
            "$(builddir)/$(plat)/$(arch)/$(mode)/OSFIdentityManagerMenu_LRG.swf",
            { prefixdir = "Interface" }
        )
    end
    add_installfiles(
        "assets/SFSE/Plugins/OSF/Settings/schemas/osf.identity.json",
        { prefixdir = "SFSE/Plugins/OSF/Settings/schemas" }
    )

    if has_config("test_fixtures") then
        add_installfiles(
            "fixtures/osf-identity/Packs/(**)",
            { prefixdir = "SFSE/Plugins/OSF/Identity/Packs" }
        )
    end

target("npc-appearance-config-tests")
    set_kind("binary")
    set_default(false)
    set_rundir(os.projectdir())
    add_files(
        "tools/tests/npc_appearance_config_tests.cpp",
        "src/Config/ConfigDetail.cpp",
        "src/Config/PackDiscovery.cpp",
        "src/Config/RuntimeFormID.cpp"
    )
    add_includedirs("src")

target("npc-appearance-preset-tests")
    set_kind("binary")
    set_default(false)
    set_rundir(os.projectdir())
    add_files(
        "tools/tests/npc_appearance_preset_tests.cpp",
        "src/Config/ConfigDetail.cpp",
        "src/Config/Preset.cpp"
    )
    add_includedirs("src")
    add_packages("glaze")

target("identity-manager-tests")
    set_kind("binary")
    set_default(false)
    set_rundir(os.projectdir())
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
    add_files(
        "tools/tests/identity_manager_tests.cpp",
        "src/Config/ConfigDetail.cpp",
        "src/Config/IdentityCatalog.cpp",
        "src/Config/ManagerConfig.cpp",
        "src/Config/StudioStore.cpp",
        "src/Integration/SettingsHandoff.cpp",
        "src/Integration/SettingsIssues.cpp",
        "src/UI/ManagerViewModel.cpp"
    )
    add_includedirs("src", "sdk")
    add_packages("glaze")

-- Native portrait regressions run without loading the game.
target("identity-portrait-tests")
    set_kind("binary")
    set_default(false)
    add_deps("commonlibsf")
    add_includedirs("src")
    add_files("tools/tests/portrait_tests.cpp")

-- Separate read-only observer for disposable test sessions. No install rule.
target("OSFIdentityObserver")
    set_kind("shared")
    set_default(false)
    add_deps("commonlibsf")
    add_packages("glaze")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "NOGDI")
    set_pcxxheader("src/pch.h")
    add_files("tools/runtime/Observer.cpp")

-- Private DXGI frame timestamps for the Neon stress test only.
target("OSFIdentityFrames")
    set_kind("shared")
    set_default(false)
    add_deps("commonlibsf")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "NOGDI")
    set_pcxxheader("src/pch.h")
    add_files("tools/runtime/Frames.cpp")

-- Opt-in test driver for a second character in the same game process.
target("OSFIdentityMenuLoad")
    set_kind("shared")
    set_default(false)
    add_deps("commonlibsf")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "NOGDI")
    set_pcxxheader("src/pch.h")
    add_files("tools/runtime/MenuLoad.cpp")

-- Standalone driver for the isolated manager scenario. Never installed.
target("OSFPortraitProbe")
    set_kind("shared")
    set_default(false)
    add_deps("commonlibsf")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "NOGDI")
    set_pcxxheader("src/pch.h")
    add_files("tools/runtime/PortraitProbe.cpp")

-- Engine-free performance cases link the production loader and scheduler.
-- No plugin rule, install target or game dependency.
target("identity-bench")
    set_kind("binary")
    set_default(false)
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
    add_includedirs("src")
    add_packages("glaze")
    add_files("tools/profiling/Benchmark.cpp",
        "src/Config/IdentityCatalog.cpp", "src/Config/ManagerConfig.cpp", "src/Config/ConfigDetail.cpp",
        "src/Config/PackDiscovery.cpp", "src/Config/Preset.cpp")

-- Standalone optimized profiling DLL. No commonlibsf.plugin deployment rule.
target("identity-profile")
    set_kind("shared")
    set_default(false)
    set_filename("OSF Identity.dll")
    set_targetdir("$(builddir)/identity-profile")
    add_deps("commonlibsf")
    add_packages("glaze")
    add_includedirs("src", "sdk", "tools/profiling")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "NOGDI", "OSF_IDENTITY_PROFILE")
    set_pcxxheader("src/pch.h")
    add_files("src/main.cpp", "src/Util/*.cpp", "src/Config/*.cpp", "src/Runtime/*.cpp",
        "src/UI/*.cpp", "src/Integration/*.cpp", "tools/profiling/Trace.cpp")

target("identity-trace-check")
    set_kind("binary")
    set_default(false)
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
    add_files("tools/profiling/Trace.cpp", "tools/profiling/TraceCheck.cpp")
