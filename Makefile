CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -pedantic
WINDRES ?= x86_64-w64-mingw32-windres

TARGET := build/maggie-stream-converter.exe
SRCS := \
	cli/converter.cpp \
	core/MaggieStreamConverter.cpp \
	core/MptLayout.cpp \
	core/ObjSequence.cpp \
	core/MptStreamWriter.cpp \
	core/TexturePayload.cpp \
	core/ProceduralTexture.cpp
HDRS := \
	core/MaggieStreamConverter.h \
	core/ConverterCore.h \
	core/MptLayout.h \
	core/ObjSequence.h \
	core/MptStreamWriter.h \
	core/TexturePayload.h \
	core/ProceduralTexture.h

IMGUI_DIR ?= Y:/SDK/imgui
SDL3_DIR ?= Y:/SDK/SDL3
GUI_TARGET := build/maggie-stream-gui.exe
RELEASE_DIR ?= release
GUI_RES := build/MaggieStreamGui.res
GUI_ICON := assets/maggie-stream.ico
GUI_SRCS := \
	gui/MaggieStreamGui.cpp \
	gui/MaggieStreamGuiPreviewIO.cpp \
	gui/MaggieStreamGuiRender.cpp \
	core/MaggieStreamConverter.cpp \
	core/MptLayout.cpp \
	core/ObjSequence.cpp \
	core/MptStreamWriter.cpp \
	core/TexturePayload.cpp \
	core/ProceduralTexture.cpp \
	$(IMGUI_DIR)/imgui.cpp \
	$(IMGUI_DIR)/imgui_draw.cpp \
	$(IMGUI_DIR)/imgui_tables.cpp \
	$(IMGUI_DIR)/imgui_widgets.cpp \
	$(IMGUI_DIR)/backends/imgui_impl_sdl3.cpp \
	$(IMGUI_DIR)/backends/imgui_impl_opengl3.cpp
GUI_HDRS := $(HDRS) gui/MaggieStreamGuiPreviewIO.h gui/MaggieStreamGuiRender.h gui/MaggieStreamGuiTypes.h gui/MaggieStreamGui.rc $(GUI_ICON)
GUI_CXXFLAGS := $(CXXFLAGS) -I. -I$(IMGUI_DIR) -I$(IMGUI_DIR)/backends -I$(SDL3_DIR)/include
GUI_LDFLAGS := -L$(SDL3_DIR)/lib -lSDL3 -lopengl32 -mwindows
TEST_TARGET := build/texture-tests.exe
TEST_SRCS := tests/TextureTests.cpp core/TexturePayload.cpp core/ProceduralTexture.cpp
PREVIEW_TEST_TARGET := build/preview-texture-tests.exe
PREVIEW_TEST_SRCS := tests/PreviewTextureTests.cpp gui/MaggieStreamGuiPreviewIO.cpp $(filter-out cli/converter.cpp,$(SRCS))

.PHONY: all cli gui test test-preview release rebuild-release clean clean-release

all: $(TARGET)

cli: $(TARGET)

gui: $(GUI_TARGET)

test: $(TEST_TARGET)
	./$(TEST_TARGET)

test-preview: $(PREVIEW_TEST_TARGET)
	./$(PREVIEW_TEST_TARGET)

$(PREVIEW_TEST_TARGET): $(PREVIEW_TEST_SRCS) $(GUI_HDRS) Makefile
	powershell -NoProfile -Command "New-Item -ItemType Directory -Force '$(dir $@)' | Out-Null"
	$(CXX) $(GUI_CXXFLAGS) -D_GLIBCXX_ASSERTIONS -o $@ $(PREVIEW_TEST_SRCS)

$(TEST_TARGET): $(TEST_SRCS) $(HDRS) Makefile
	powershell -NoProfile -Command "New-Item -ItemType Directory -Force '$(dir $@)' | Out-Null"
	$(CXX) $(CXXFLAGS) -D_GLIBCXX_ASSERTIONS -I. -o $@ $(TEST_SRCS)

release: cli gui
	powershell -NoProfile -Command '$$root = (Resolve-Path -LiteralPath ".").Path; $$target = [IO.Path]::GetFullPath((Join-Path $$root "$(RELEASE_DIR)")); if (-not $$target.StartsWith($$root + [IO.Path]::DirectorySeparatorChar)) { throw ("Refusing to package outside workspace: " + $$target) }; if (Test-Path -LiteralPath $$target) { Remove-Item -LiteralPath $$target -Recurse -Force }; New-Item -ItemType Directory -Force $$target | Out-Null; New-Item -ItemType Directory -Force (Join-Path $$target "tools") | Out-Null; Copy-Item -Force "$(TARGET)" $$target; Copy-Item -Force "$(GUI_TARGET)" $$target; Copy-Item -Force "$(SDL3_DIR)/bin/SDL3.dll" $$target; Copy-Item -Force "README.md" $$target; Copy-Item -Force "tools/bake_fbx_to_obj_sequence.py" (Join-Path $$target "tools"); if (Test-Path -LiteralPath "samples") { $$samplesTarget = Join-Path $$target "samples"; New-Item -ItemType Directory -Force $$samplesTarget | Out-Null; Get-ChildItem -LiteralPath "samples" | Copy-Item -Destination $$samplesTarget -Recurse -Force }; Write-Host ("Release package written to " + $$target)'

rebuild-release:
	$(MAKE) clean
	$(MAKE) release

$(TARGET): $(SRCS) $(HDRS) Makefile
	powershell -NoProfile -Command "New-Item -ItemType Directory -Force '$(dir $@)' | Out-Null"
	$(CXX) $(CXXFLAGS) -I. -o $@ $(SRCS)

$(GUI_RES): gui/MaggieStreamGui.rc $(GUI_ICON) Makefile
	powershell -NoProfile -Command "New-Item -ItemType Directory -Force '$(dir $@)' | Out-Null"
	$(WINDRES) $< -O coff -o $@

$(GUI_TARGET): $(GUI_SRCS) $(GUI_HDRS) $(GUI_RES) Makefile
	powershell -NoProfile -Command "New-Item -ItemType Directory -Force '$(dir $@)' | Out-Null"
	$(CXX) $(GUI_CXXFLAGS) -o $@ $(GUI_SRCS) $(GUI_RES) $(GUI_LDFLAGS)
	powershell -NoProfile -Command "Copy-Item -Force '$(SDL3_DIR)/bin/SDL3.dll' '$(dir $@)SDL3.dll'"

clean:
	powershell -NoProfile -Command "if (Test-Path 'build') { Remove-Item -Recurse -Force 'build' }"

clean-release:
	powershell -NoProfile -Command '$$root = (Resolve-Path -LiteralPath ".").Path; $$target = [IO.Path]::GetFullPath((Join-Path $$root "$(RELEASE_DIR)")); if (-not $$target.StartsWith($$root + [IO.Path]::DirectorySeparatorChar)) { throw ("Refusing to clean outside workspace: " + $$target) }; if (Test-Path -LiteralPath $$target) { Remove-Item -LiteralPath $$target -Recurse -Force }'
