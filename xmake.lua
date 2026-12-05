add_rules("mode.debug", "mode.release")

if is_plat("windows") then
    set_toolchains("clang-cl")
end

local levimcRepoUrl = os.getenv("LEVIMC_LOCAL_REPO")
if levimcRepoUrl and os.isdir(levimcRepoUrl) then
    add_repositories("levimc-repo " .. levimcRepoUrl)
else
    add_repositories("levimc-repo https://github.com/LiteLDev/xmake-repo.git")
end

-- xmake's declaration scope resolves package dependencies before rule callbacks.
-- The packer verifies this pin against the release identity in version.json.
local llVersion = "26.60.13"

add_requires("levilamina " .. llVersion, { configs = { target_type = "server" } })
add_requires("levibuildscript")
add_requires("nlohmann_json v3.12.0")
add_requires("sqlite3 3.54.0+100", {system = false})

if not has_config("vs_runtime") then
    set_runtimes("MD")
end

rule("gamemod.modpacker")
    after_build(function(target)
        import("core.base.json")
        local releaseVersion = json.loadfile(path.join(os.projectdir(), "version.json"))
        assert(releaseVersion and releaseVersion.leviLaminaVersion == llVersion,
               "version.json LeviLamina version does not match the SDK pin in xmake.lua")
        local major, minor, patch = llVersion:match("^(%d+)%.(%d+)%.(%d+)$")
        local revision = releaseVersion.revision
        assert(patch and type(revision) == "number" and revision % 1 == 0 and revision >= 1 and revision <= 999,
               "Invalid LeviLamina version or release revision")
        assert(releaseVersion.version == string.format("%s.%s.%d", major, minor, tonumber(patch) * 1000 + revision),
               "version must match the LeviLamina SDK pin and revision")
        local variables = {
            modName    = "GameMOD-Tacz",
            modFile    = "GameMOD-Tacz.dll",
            modVersion = releaseVersion.version,
        }
        local manifest = io.readfile(path.join(os.projectdir(), "manifest.json"))
        assert(manifest, "Missing manifest.json")
        manifest = manifest:gsub("%${(.-)}", function(key)
            return variables[key] or "${" .. key .. "}"
        end)

        local outputdir  = path.join(os.projectdir(), "bin", variables.modName)
        local sourcefile = target:targetfile()
        local sourcepdb  = path.join(path.directory(sourcefile), path.basename(sourcefile) .. ".pdb")
        os.mkdir(outputdir)
        os.cp(sourcefile, path.join(outputdir, variables.modFile))
        if os.isfile(sourcepdb) then
            os.cp(sourcepdb, path.join(outputdir, path.basename(variables.modFile) .. ".pdb"))
        end
        io.writefile(path.join(outputdir, "manifest.json"), manifest)
        cprint("${bright green}[Mod Packer]: ${reset}GameMOD-Tacz generated to " .. outputdir)
    end)
rule_end()

target("GameMOD-Tacz")
    set_default(true)
    add_rules("@levibuildscript/linkrule")
    add_rules("gamemod.modpacker")
    set_kind("shared")
    set_languages("c++23")
    set_symbols("debug")

    if is_plat("windows") then
        add_defines("NOMINMAX", "UNICODE", "LL_PLAT_S")
        set_exceptions("cxx")
        add_cxflags("/utf-8", "/W4", "/w44265", "/w44289", "/w44296", "/w45263", "/w44738", "/w45204")
        add_cxflags(
            "/EHs",
            "-Wno-microsoft-cast",
            "-Wno-invalid-offsetof",
            "-Wno-c++2b-extensions",
            "-Wno-microsoft-include",
            "-Wno-overloaded-virtual",
            "-Wno-ignored-qualifiers",
            "-Wno-missing-field-initializers",
            "-Wno-potentially-evaluated-expression",
            "-Wno-pragma-system-header-outside-header",
            { tools = { "clang_cl" } }
        )
    end

    add_packages("levilamina", "nlohmann_json", "sqlite3")
    add_includedirs("src", "third_party/hologramlib/include")
    add_headerfiles("src/**.h")
    add_files("src/**.cpp")
target_end()
