cmake_minimum_required(VERSION 3.21)
project(InkSprout LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 公開名：ファイル名に使う英字と、画面とログに出す名前
set(AF2_PRODUCT "InkSprout")
set(AF2_PRODUCT_TITLE "InkSprout")
# 版は aviutl2.toml の version に書く（ほかの場所には書かない）
file(STRINGS aviutl2.toml AF2_TOML_VERSION REGEX "^version = \"")
string(REGEX REPLACE "^version = \"([^\"]+)\".*" "\\1" AF2_TOML_VERSION "${AF2_TOML_VERSION}")
set(AF2_VERSION "${AF2_TOML_VERSION}" CACHE STRING "プラグインの版（aviutl2-cli の AU2_PROJECT_VERSION を渡す）")
option(AF2_BUILD_PLUGIN "AviUtl2 プラグインを作る（Windows のみ）" ${WIN32})
option(AF2_BUILD_TESTS "core の単体テストと af2cli を作る" ON)
option(AF2_DIAG "SDK の動きを確かめる診断ログを入れる（開発用）" OFF)
option(AF2_FAKE_SHADERS "fxc なしで中身のないシェーダーを入れる（コンパイル確認専用。動かない）" OFF)

if(MSVC)
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
	add_compile_options(/utf-8 /W4 /permissive- /EHsc /MP)
	add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
	add_compile_options(-Wall -Wextra)
endif()

configure_file(src/plugin/version.h.in ${CMAKE_BINARY_DIR}/generated/af2_version.h @ONLY)

#----------------------------------------------------------------------
# core：OSに依存しない部分
add_library(af2core STATIC
	src/core/arrival.cpp
	src/core/distance.cpp
	src/core/fmm.cpp
	src/core/half.cpp
	src/core/hash.cpp
	src/core/margin.cpp
	src/core/noise.cpp
	src/core/seeds.cpp
	src/core/speed_map.cpp
	src/core/bridge.cpp
	src/core/color_space.cpp
	src/core/fill.cpp
	src/core/fill_plan.cpp
	src/core/speed_table.cpp
	src/core/pipeline.cpp
	src/core/resample.cpp
	src/core/progress_timeline.cpp
	src/core/char_order.cpp
	src/core/parts.cpp
	src/core/color_parts.cpp
	src/core/trail.cpp
	src/core/seed_trail.cpp
	src/core/placement.cpp
	src/core/strokes.cpp
	src/core/shards.cpp
	src/core/grains.cpp
	src/core/tiles.cpp
	src/core/digest.cpp
)
target_include_directories(af2core PUBLIC src)
# S8：前処理を並列に動かす（std::thread）
find_package(Threads REQUIRED)
target_link_libraries(af2core PUBLIC Threads::Threads)

#----------------------------------------------------------------------
# テストと確認用プログラム
if(AF2_BUILD_TESTS)
	enable_testing()
	add_executable(af2_tests tests/test_main.cpp)
	target_link_libraries(af2_tests PRIVATE af2core)
	add_test(NAME core COMMAND af2_tests)

	add_executable(af2cli tools/af2cli/main.cpp)
	target_link_libraries(af2cli PRIVATE af2core)
	target_include_directories(af2cli PRIVATE third_party/stb)
	if(NOT MSVC)
		set_source_files_properties(tools/af2cli/main.cpp PROPERTIES COMPILE_OPTIONS "-Wno-missing-field-initializers")
	endif()
	add_test(NAME cli_circle COMMAND af2cli gen-circle ${CMAKE_BINARY_DIR}/test_circle.png 64)
	add_test(NAME cli_pad COMMAND af2cli pad ${CMAKE_BINARY_DIR}/test_circle.png ${CMAKE_BINARY_DIR}/test_circle_pad.png 8)
	set_tests_properties(cli_pad PROPERTIES DEPENDS cli_circle)
	# S1：T と各秒の絵（円・四角・迷路）。PNGは test.yml で成果物にする
	add_test(NAME cli_circle400 COMMAND af2cli gen-circle ${CMAKE_BINARY_DIR}/s1_circle.png 400)
	add_test(NAME cli_square COMMAND af2cli gen-square ${CMAKE_BINARY_DIR}/s1_square.png 400)
	add_test(NAME cli_maze COMMAND af2cli gen-maze ${CMAKE_BINARY_DIR}/s1_maze.png 12 12 7)
	add_test(NAME arrival_circle COMMAND af2cli arrival ${CMAKE_BINARY_DIR}/s1_circle.png ${CMAKE_BINARY_DIR}/s1_circle 0 0 4 100 100 30 2)
	add_test(NAME arrival_square COMMAND af2cli arrival ${CMAKE_BINARY_DIR}/s1_square.png ${CMAKE_BINARY_DIR}/s1_square -150 -150 4 100 150 30 3)
	add_test(NAME arrival_maze COMMAND af2cli arrival ${CMAKE_BINARY_DIR}/s1_maze.png ${CMAKE_BINARY_DIR}/s1_maze -150 -150 2 100 400 30 5)
	add_test(NAME arrival_maze_border50 COMMAND af2cli arrival ${CMAKE_BINARY_DIR}/s1_maze.png ${CMAKE_BINARY_DIR}/s1_maze_b50 -150 -150 2 50 400 30 2)
	set_tests_properties(arrival_circle PROPERTIES DEPENDS cli_circle400)
	set_tests_properties(arrival_square PROPERTIES DEPENDS cli_square)
	set_tests_properties(arrival_maze arrival_maze_border50 PROPERTIES DEPENDS cli_maze)
	# S2：点5個と遅延、ノイズ始点
	add_test(NAME arrival_points COMMAND af2cli arrival-points ${CMAKE_BINARY_DIR}/s1_square.png ${CMAKE_BINARY_DIR}/s2_points
		"-100,-100,4,0;100,-100,4,0.5;-100,100,4,1;100,100,4,1.5;0,0,20,2" 100 150 30 3)
	add_test(NAME arrival_noise COMMAND af2cli arrival-noise ${CMAKE_BINARY_DIR}/s1_square.png ${CMAKE_BINARY_DIR}/s2_noise 2 4 80 100 1 0 100 100 30 3)
	set_tests_properties(arrival_points arrival_noise PROPERTIES DEPENDS cli_square)
	# S3：速度マップ（影響度0・100・−100、種類ごと）
	add_test(NAME map_flow COMMAND af2cli arrival-map ${CMAKE_BINARY_DIR}/s1_circle.png ${CMAKE_BINARY_DIR}/s3_flow flow 100 4 -100 0 150 30 2)
	add_test(NAME map_flow0 COMMAND af2cli arrival-map ${CMAKE_BINARY_DIR}/s1_circle.png ${CMAKE_BINARY_DIR}/s3_flow0 flow 0 4 -100 0 150 30 2)
	add_test(NAME map_flowneg COMMAND af2cli arrival-map ${CMAKE_BINARY_DIR}/s1_circle.png ${CMAKE_BINARY_DIR}/s3_flowneg flow -100 4 -100 0 150 30 2)
	add_test(NAME map_border COMMAND af2cli arrival-map ${CMAKE_BINARY_DIR}/s1_maze.png ${CMAKE_BINARY_DIR}/s3_border border 100 4 -150 -150 400 30 2)
	add_test(NAME map_turb COMMAND af2cli arrival-map ${CMAKE_BINARY_DIR}/s1_square.png ${CMAKE_BINARY_DIR}/s3_turb turb 100 4 0 0 150 30 2)
	add_test(NAME map_all COMMAND af2cli arrival-map ${CMAKE_BINARY_DIR}/s1_square.png ${CMAKE_BINARY_DIR}/s3_all border,flow,turb 100 4 0 0 150 30 2)
	set_tests_properties(map_flow map_flow0 map_flowneg PROPERTIES DEPENDS cli_circle400)
	set_tests_properties(map_border PROPERTIES DEPENDS cli_maze)
	set_tests_properties(map_turb map_all PROPERTIES DEPENDS cli_square)
	# S4：離れた筆画を自動ブリッジでつなぎ、始点1つで全部に届く（届かなければ終了コード3）
	add_test(NAME cli_strokes COMMAND af2cli gen-strokes ${CMAKE_BINARY_DIR}/s4_strokes.png)
	add_test(NAME bridge_auto COMMAND af2cli arrival-bridge ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s4_auto 0 0 3 100 -240 -60 200 30 3)
	add_test(NAME bridge_none COMMAND af2cli arrival-bridge ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s4_none 0 0 3 100 -240 -60 200 30 3 0)
	add_test(NAME bridge_expand COMMAND af2cli arrival-bridge ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s4_expand 6 0 3 100 -240 -60 200 30 3)
	add_test(NAME bridge_border0 COMMAND af2cli arrival-bridge ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s4_border0 0 0 3 0 -240 -60 200 30 3 0)
	set_tests_properties(bridge_auto bridge_none bridge_expand bridge_border0 PROPERTIES DEPENDS cli_strokes)
	# S5：塗り1の見本の連番（軌跡・到達順・フィット・単色・縁のぼかし）
	add_test(NAME fill_trail COMMAND af2cli fill-seq ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s5_trail trail -240 -60 300 1.5 0 4 5)
	add_test(NAME fill_order COMMAND af2cli fill-seq ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s5_order order -240 -60 300 4 0 4 5)
	add_test(NAME fill_fit COMMAND af2cli fill-seq ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s5_fit fit -240 -60 300 1 0 4 5)
	add_test(NAME fill_color COMMAND af2cli fill-seq ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s5_color color -240 -60 300 1 0 4 5)
	add_test(NAME fill_blur COMMAND af2cli fill-seq ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s5_blur color -240 -60 300 1 30 4 5)
	set_tests_properties(fill_trail fill_order fill_fit fill_color fill_blur PROPERTIES DEPENDS cli_strokes)
	# S6：波・退場・拡大縮小とぼかし・合成モードの見本
	add_test(NAME style_wave COMMAND af2cli fill-style ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s6_wave wave -240 -60 300 5 4)
	add_test(NAME style_exit COMMAND af2cli fill-style ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s6_exit exit -240 -60 300 6 5)
	add_test(NAME style_grow COMMAND af2cli fill-style ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s6_grow grow -240 -60 300 4 4)
	add_test(NAME style_blend COMMAND af2cli fill-style ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s6_blend blend -240 -60 300 1 4)
	add_test(NAME style_layers COMMAND af2cli fill-style ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s6_layers layers -240 -60 300 1 4)
	add_test(NAME style_growgrad COMMAND af2cli fill-style ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s6_growgrad growgrad -240 -60 300 4 4)
	add_test(NAME style_keep COMMAND af2cli fill-style ${CMAKE_BINARY_DIR}/s4_strokes.png ${CMAKE_BINARY_DIR}/s6_keep keep -240 -60 300 4 4)
	set_tests_properties(style_wave style_exit style_grow style_blend style_layers style_growgrad style_keep PROPERTIES DEPENDS cli_strokes)

	# 設定項目の定義の検査（Windows 以外では windows.h の代わりを使う）
	add_executable(af2_items_check
		tests/items_check.cpp
		src/plugin/items.cpp
		src/plugin/buttons.cpp
		src/plugin/presets.cpp
		src/plugin/log.cpp
	)
	target_include_directories(af2_items_check PRIVATE src src/plugin ${CMAKE_BINARY_DIR}/generated)
	target_link_libraries(af2_items_check PRIVATE af2core)
	target_include_directories(af2_items_check SYSTEM PRIVATE third_party/aviutl2_sdk)
	if(NOT WIN32)
		target_include_directories(af2_items_check SYSTEM BEFORE PRIVATE tests/shim)
	endif()
	add_test(NAME items COMMAND af2_items_check)
	# S8：前処理の速さを測る（小さい画像で動くことだけ見る。1080p・4K の数字は test.yml のログに出す）
	add_test(NAME cli_bench COMMAND af2cli bench 480 270 text 2 1)
endif()

#----------------------------------------------------------------------
# プラグイン（.auf2 = DLL）
if(AF2_BUILD_PLUGIN)
	set(AF2_SHADERS
		pad_ps
		diag_probe_ps
		render_ps
		blur_ps
		composite_ps
		final_ps
		slope_ps
		look_ps
		warp_ps
		light_ps
		down_ps
		streak_ps
		glow_ps
		digest_ps
		place_ps
		switch_ps
		ink_ps
		shard_ps
		grain_ps
	)
	set(AF2_SHADER_DIR ${CMAKE_BINARY_DIR}/generated/shaders)
	file(MAKE_DIRECTORY ${AF2_SHADER_DIR})

	if(NOT AF2_FAKE_SHADERS)
		if(NOT FXC)
			file(GLOB _fxc_candidates "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64/fxc.exe")
			if(_fxc_candidates)
				list(SORT _fxc_candidates)
				list(REVERSE _fxc_candidates)
				list(GET _fxc_candidates 0 _fxc_latest)
			endif()
			find_program(FXC NAMES fxc fxc.exe HINTS ENV WindowsSdkVerBinPath PATH_SUFFIXES x64)
			if(NOT FXC AND _fxc_latest)
				set(FXC ${_fxc_latest} CACHE FILEPATH "fxc" FORCE)
			endif()
		endif()
		if(NOT FXC)
			message(FATAL_ERROR "fxc.exe が見つかりません（Windows SDK が必要）。-DFXC=... で指定してください")
		endif()
		message(STATUS "fxc: ${FXC}")
	endif()

	set(AF2_SHADER_HEADERS)
	file(GLOB AF2_SHADER_INCLUDES ${CMAKE_SOURCE_DIR}/src/shaders/*.hlsli)
	foreach(name ${AF2_SHADERS})
		set(src ${CMAKE_SOURCE_DIR}/src/shaders/${name}.hlsl)
		set(out ${AF2_SHADER_DIR}/${name}.h)
		if(name MATCHES "_cs$")
			set(profile cs_5_0)
			set(entry csmain)
		else()
			set(profile ps_5_0)
			set(entry psmain)
		endif()
		if(AF2_FAKE_SHADERS)
			file(WRITE ${out} "#pragma once\nconst BYTE g_${name}[] = { 0 };\n")
		else()
			# シェーダーリフレクションをSDKが使うので、/Qstrip_reflect は付けない
			add_custom_command(
				OUTPUT ${out}
				COMMAND ${FXC} /nologo /T ${profile} /E ${entry} /O3 /WX /I ${CMAKE_SOURCE_DIR}/src/shaders /Vn g_${name} /Fh ${out} ${src}
				DEPENDS ${src} ${AF2_SHADER_INCLUDES}
				COMMENT "fxc ${name}.hlsl"
				VERBATIM)
		endif()
		list(APPEND AF2_SHADER_HEADERS ${out})
	endforeach()

	add_library(af2plugin SHARED
		src/plugin/main.cpp
		src/plugin/items.cpp
		src/plugin/buttons.cpp
		src/plugin/presets.cpp
		src/plugin/anchors.cpp
		src/plugin/gpu.cpp
		src/plugin/gpu_cache.cpp
		src/plugin/readback.cpp
		src/plugin/diag.cpp
		src/plugin/engine.cpp
		src/plugin/settings.cpp
		src/plugin/clock.cpp
		src/plugin/layers.cpp
		src/plugin/log.cpp
		src/plugin/proc_video.cpp
		${AF2_SHADER_HEADERS}
	)
	set_target_properties(af2plugin PROPERTIES OUTPUT_NAME ${AF2_PRODUCT} PREFIX "")
	target_include_directories(af2plugin PRIVATE
		src
		${CMAKE_BINARY_DIR}/generated
	)
	# SDKのヘッダーの警告は出さない
	target_include_directories(af2plugin SYSTEM PRIVATE third_party/aviutl2_sdk)
	target_compile_definitions(af2plugin PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN AF2_DIAG=$<BOOL:${AF2_DIAG}>)
	target_link_libraries(af2plugin PRIVATE af2core)
	if(MINGW)
		target_link_options(af2plugin PRIVATE -static -static-libgcc -static-libstdc++)
	endif()
endif()
