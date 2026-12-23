-- xmake build of Shokado and Bento, mirroring the Makefile.
--
--   xmake f -m debug|release [--cplusplus=y] [--asan=y] [--ubsan=y] [--tsan=y]
--   xmake                               build libshokado, libbento, every tool and std.sbc
--   xmake install -o .                  copy the tools to the top of the tree (like make install)
--   xmake unified                       write bento.h
--   xmake format                        run tools/format.py
--   xmake inventory                     run tools/inventory.py
--   xmake project -k compile_commands   for clangd and other language servers

set_project("shokado")
set_version("0.1.1-alpha")
set_xmakever("2.8.0")

add_rules("mode.debug", "mode.release")

-- xmake's compile cache builds preprocessed output, which makes clang warn about macro expansions
-- (-Wunused-value) that it ignores in a normal build.
set_policy("build.ccache", false)
set_policy("generator.vsxmake.root_sln", true)
set_defaultmode("release")

set_config("builddir", ".build")

option("cplusplus", { default = false, description = "Compile the C sources as C++11 (like CPLUSPLUS=1)." })
option("asan",      { default = false, description = "Build with AddressSanitizer (like ASAN=1)." })
option("ubsan",     { default = false, description = "Build with UndefinedBehaviorSanitizer (like UBSAN=1)." })
option("tsan",      { default = false, description = "Build with ThreadSanitizer (like TSAN=1)." })

-- python3 on Unix, python on Windows
local function python(find_tool)
	local tool = find_tool("python3") or find_tool("python")
	return tool and tool.program or "python3"
end

local SHOKADO_SRC = "src/lib/shokado"
local BENTO_SRC   = "src/lib/bento"
local BINSRC      = "src/bin"

local function sanitizing()
	return has_config("asan") or has_config("ubsan") or has_config("tsan")
end

-- Flags shared by every target
if has_config("cplusplus") then
	set_languages("c++11")
	set_exceptions("none")
	add_cxxflags("-fno-rtti", { tools = {"gcc", "clang" }})
	add_cxxflags("/GR-", { tools = {"cl", "clang_cl" }})
else
	set_languages("c11")
end

-- -Wall -Wextra -pedantic like the Makefile; MSVC's /W4 is far noisier than that, so cl gets /W3.
if get_config("toolchain") == nil and is_plat("windows") or get_config("toolchain") == "msvc" then
	set_warnings("all")
else
	set_warnings("allextra", "pedantic")
end
add_cxflags("-Wno-language-extension-token", { tools = {"clang", "clang_cl" }})
add_cxflags("-fvisibility=hidden", { tools = {"gcc", "clang" }})
if is_plat("windows") then
	add_defines("_CRT_SECURE_NO_WARNINGS")
end

-- use 8MiB stack (like Makefile) on Win32 and Linux
if is_plat("windows") then
	add_ldflags("/STACK:8388608", { force = true })
elseif is_plat("mingw") then
	add_ldflags("-Wl,--stack,8388608", { force = true })
end

if is_mode("debug") then
	add_defines("BENTO_DEBUG")
elseif is_mode("release") then
	add_defines("NDEBUG")
	set_strip("all")
	add_cxflags("-fno-ident", "-fno-stack-protector", "-fcf-protection=none", "-ffunction-sections", "-fdata-sections", { tools = {"gcc", "clang" }})
	add_cxflags("-U_FORTIFY_SOURCE", { tools = { "gcc", "clang" }})

	if not is_plat("windows", "mingw") then
		add_cxflags("-fno-stack-clash-protection", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables", {tools = {"gcc", "clang"}})
	end

	add_ldflags("-Wl,--gc-sections", "-Wl,--build-id=none", {tools = {"gcc", "clang"}})
end

if has_config("asan")  then set_policy("build.sanitizer.address", true) end
if has_config("ubsan") then set_policy("build.sanitizer.undefined", true) end
if has_config("tsan")  then set_policy("build.sanitizer.thread", true) end

-- Pin glibc symbol versions on x86_64 Linux (like makefile)
local pin_glibc = is_plat("linux") and is_arch("x86_64") and not sanitizing()
if pin_glibc then
	add_cxflags("-include " .. path.join(os.projectdir(), BINSRC, "skd_glibc.h"), {force = true})
end

-- Every .c file is compiled as C++ when --cplusplus=y
local function add_sources(pattern)
	if has_config("cplusplus") then
		add_files(pattern, {sourcekind = "cxx"})
	else
		add_files(pattern)
	end
end

target("shokado")
	set_kind("static")
	add_sources(SHOKADO_SRC .. "/*.c")
	add_headerfiles(SHOKADO_SRC .. "/(*.h)", SHOKADO_SRC .. "/(tab/*.inl)", SHOKADO_SRC .. "/(math/*.inl)")
	add_includedirs(SHOKADO_SRC, {public = true})

target("bento")
	set_kind("static")
	add_deps("shokado")
	add_sources(BENTO_SRC .. "/*.c")
	add_headerfiles(BENTO_SRC .. "/(*.h)", BENTO_SRC .. "/(tab/*.inl)")
	add_includedirs(BENTO_SRC, {public = true})

-- Each src/bin/skd_NAME.c is a program skd-NAME
local function program(file, prefix)
	local name = path.basename(file):gsub("^" .. prefix .. "_", prefix .. "-")
	target(name)
		set_kind("binary")
		add_sources(file)
		add_sources(BINSRC .. "/skd_host.c")
		if prefix == "bto" then
			add_sources(BINSRC .. "/bto_host.c")
			add_deps("bento")
		else
			add_deps("shokado")
		end
		if pin_glibc and is_mode("release") then
			after_link(function (target)
				import("lib.detect.find_tool")
				os.vrunv(python(find_tool), {path.join(os.projectdir(), "tools/glibc.py"), target:targetfile()})
			end)
		end
	target_end()
end

for _, file in ipairs(os.files(path.join(os.scriptdir(), BINSRC, "skd_*.c"))) do
	if path.filename(file) ~= "skd_host.c" then
		program(path.join(BINSRC, path.filename(file)), "skd")
	end
end
for _, file in ipairs(os.files(path.join(os.scriptdir(), BINSRC, "bto_*.c"))) do
	if path.filename(file) ~= "bto_host.c" then
		program(path.join(BINSRC, path.filename(file)), "bto")
	end
end

-- The standard library, compiled once with bto-c
target("std")
	set_kind("phony")
	add_deps("bto-c")
	on_build(function (target)
		import("core.project.depend")
		local compiler = target:dep("bto-c"):targetfile()
		local input    = path.join(os.projectdir(), "std/std.bento")
		local output   = path.join(path.directory(compiler), "std.sbc")

		depend.on_changed(function ()
			os.vrunv(compiler, {"-o", output, input})
		end, {files = {input, compiler}, dependfile = target:dependfile(output)})
	end)
	on_install(function (target)
		local compiler = target:dep("bto-c"):targetfile()
		os.cp(path.join(path.directory(compiler), "std.sbc"), path.join(target:installdir(), "bin") .. "/")
	end)

-- Helper scripts, run as `xmake unified`, `xmake format` and `xmake inventory`.
local function python_task(name, description, args)
	task(name)
		set_category("plugin")
		on_run(function ()
			import("lib.detect.find_tool")
			os.cd(os.projectdir())
			os.execv(python(find_tool), args)
		end)
		set_menu({ usage = "xmake " .. name, description = description, options = {} })
	task_end()
end

python_task("unified"  , "Write the single-header build, bento.h." , { "tools/unified.py", SHOKADO_SRC, BENTO_SRC, "bento.h" })
python_task("format"   , "Format the sources with tools/format.py.", { "tools/format.py" })
python_task("inventory", "Run tools/inventory.py."                 , { "tools/inventory.py" })
