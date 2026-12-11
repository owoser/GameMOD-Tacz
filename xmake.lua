add_rules("mode.debug", "mode.release")

option("target_type")
    set_default("server")
    set_showmenu(true)
    set_description("Build target side: server or client")
    set_values("server", "client")
option_end()

local targetType = get_config("target_type") or "server"
local llVersion = "26.60.14"

if is_plat("windows") then
    set_toolchains("clang-cl")
end

local levimcRepoUrl = os.getenv("LEVIMC_LOCAL_REPO")
if levimcRepoUrl and os.isdir(levimcRepoUrl) then
    add_repositories("levimc-repo " .. levimcRepoUrl)
else
    add_repositories("levimc-repo https://github.com/LiteLDev/xmake-repo.git")
end

add_requires("levilamina " .. llVersion, {configs = {target_type = targetType}})
add_requires("levibuildscript")
add_requires("nlohmann_json v3.12.0")
if targetType == "server" then
    add_requires("sqlite3 3.54.0+100", {system = false})
    add_requires("miniz")
end

if not has_config("vs_runtime") then
    set_runtimes("MD")
end

if targetType == "server" then
    target("sgpk")
        set_kind("static")
        set_languages("c++23")
        set_runtimes("MD")
        add_cxflags("/W0", "/utf-8")
        add_packages("miniz")
        add_includedirs("third_party/sgpk/include")
        add_files("third_party/sgpk/src/*.cpp")
    target_end()
end

rule("gamemod.modpacker")
    after_build(function(target)
        import("core.base.json")
        local releaseVersion = json.loadfile(path.join(os.projectdir(), "version.json"))
        assert(releaseVersion and releaseVersion.version, "Missing release version metadata")
        assert(releaseVersion.leviLaminaVersion == llVersion,
               "version.json LeviLamina version does not match the SDK pin in xmake.lua")
        local variables = {
            modName = "BedrockOps",
            modFile = "BedrockOps.dll",
            modVersion = releaseVersion.version,
            modBuildLoaderVersion = llVersion,
        }
        local template = targetType == "client" and "manifest-client.json" or "manifest.json"
        local manifest = io.readfile(path.join(os.projectdir(), template))
        assert(manifest, "Missing " .. template)
        manifest = manifest:gsub("%${(.-)}", function(key)
            return variables[key] or "${" .. key .. "}"
        end)

        local outputdir = path.join(os.projectdir(), "bin", variables.modName)
        if os.isdir(outputdir) then
            os.tryrm(outputdir)
        end
        os.mkdir(outputdir)
        local sourcefile = target:targetfile()
        local sourcepdb = path.join(path.directory(sourcefile), path.basename(sourcefile) .. ".pdb")
        os.cp(sourcefile, path.join(outputdir, variables.modFile))
        if os.isfile(sourcepdb) then
            os.cp(sourcepdb, path.join(outputdir, path.basename(variables.modFile) .. ".pdb"))
        end
        io.writefile(path.join(outputdir, "manifest.json"), manifest)
        local langDir = path.join(os.projectdir(), "resources", "lang")
        if os.isdir(langDir) then
            os.mkdir(path.join(outputdir, "resources"))
            os.cp(langDir, path.join(outputdir, "resources", "lang"))
        end
        -- LeviLamina discovers native-mod packs in these root-level directories.
        local packsDir = path.join(os.projectdir(), "resources", "packs")
        for _, pack in ipairs({{"behavior_packs", "bedrockops_bp"}, {"resource_packs", "bedrockops_rp"}}) do
            local parent = path.join(outputdir, pack[1])
            os.mkdir(parent)
            os.cp(path.join(packsDir, pack[2]), path.join(parent, pack[2]))
        end
        if targetType == "client" then
            local icons = path.join(os.projectdir(), "resources", "client", "icons")
            if os.isdir(icons) then
                os.mkdir(path.join(outputdir, "resources", "client"))
                os.cp(icons, path.join(outputdir, "resources", "client", "icons"))
            end
        else
            local shopJson = path.join(os.projectdir(), "data", "shop.json")
            if os.isfile(shopJson) then
                os.mkdir(path.join(outputdir, "data"))
                os.cp(shopJson, path.join(outputdir, "data", "shop.json"))
            end
        end
        cprint("${bright green}[Mod Packer]: ${reset}" .. targetType .. " mod generated to " .. outputdir)
    end)
rule_end()

target("BedrockOps")
    set_default(true)
    add_rules("@levibuildscript/linkrule")
    add_rules("gamemod.modpacker")
    set_kind("shared")
    set_languages("c++23")
    set_symbols("debug")

    if is_plat("windows") then
        set_toolchains("clang-cl")
        set_exceptions("cxx")
        add_defines("NOMINMAX", "UNICODE")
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
            {tools = {"clang_cl"}}
        )
    end

    add_packages("levilamina", "levibuildscript", "nlohmann_json")
    add_includedirs("src-common", "third_party/tacz-sdk/include")
    add_headerfiles("src-common/**.h")

    if targetType == "server" then
        add_defines("LL_PLAT_S", "GAMEMOD_SERVER")
        add_packages("sqlite3")
        add_deps("sgpk")
        add_linkdirs("third_party/tacz-sdk/lib/server")
        add_links("tacz")
        add_includedirs("third_party/tacz-sdk/include", "third_party/sgpk/include", "third_party/hologramlib/include", "src")
        add_headerfiles("src/**.h")
        add_files("src-common/**.cpp", "src/**.cpp")
    else
        add_defines("LL_PLAT_C", "GAMEMOD_CLIENT")
        add_linkdirs("third_party/tacz-sdk/lib/client")
        add_links("tacz")
        add_includedirs("src-client")
        add_headerfiles("src-client/**.h")
        add_files("src-common/**.cpp", "src-client/**.cpp")
        add_syslinks("windowscodecs", "ole32", "imm32", "gdi32", "user32")
    end
target_end()
