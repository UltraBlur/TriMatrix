# =============================================================================
#  TriMatrix — OpenFX plugin for DaVinci Resolve (macOS / Metal + CPU)
#
#   make            build the .ofx.bundle
#   make test       build + run the math / colour science unit tests
#                   (also compiles the Metal shader, so shader errors are caught)
#   make test-metal build + run the Metal-vs-CPU numerical comparison
#   make check      test + test-metal
#   make install    copy the bundle to /Library/OFX/Plugins
#   make clean
#
#  No external dependency: only Xcode's clang / metal toolchain and the OpenFX
#  SDK that ships with DaVinci Resolve.
# =============================================================================

RESOLVE_OFX_DIR ?= /Library/Application Support/Blackmagic Design/DaVinci Resolve/Developer/OpenFX
OFX_INCLUDE     := "$(RESOLVE_OFX_DIR)/OpenFX-1.4/include"
OFX_SUPPORT_INC := "$(RESOLVE_OFX_DIR)/Support/include"
OFX_SUPPORT_SRC := "$(RESOLVE_OFX_DIR)/Support/Library"

CXX      ?= /usr/bin/clang++
ARCH     ?= -arch arm64
# -arch x86_64 may be added for a universal binary (Rosetta support)
CXXFLAGS := -std=c++17 -O2 -fvisibility=hidden -DGL_SILENCE_DEPRECATION \
            -I$(OFX_INCLUDE) -I$(OFX_SUPPORT_INC) -Isrc -Ibuild $(ARCH) \
            -Wall -Wextra -Wno-unused-parameter -Wno-deprecated-declarations
LDFLAGS  := -bundle -fvisibility=hidden $(ARCH) \
            -framework Metal -framework AppKit -framework OpenGL

BUNDLE   := TriMatrix.ofx.bundle
BINARY   := $(BUNDLE)/Contents/MacOS/TriMatrix.ofx
OBJDIR   := build/obj

PLUGIN_SRC := src/ChromaTriPlugin.cpp src/TriangleInteract.cpp src/MetalKernel.mm
PLUGIN_OBJ  := $(patsubst src/%.cpp,$(OBJDIR)/%.o,$(patsubst src/%.mm,$(OBJDIR)/%.o,$(PLUGIN_SRC)))
# the SDK path contains spaces, which GNU make 3.81 cannot escape in
# prerequisites -> expose it through a space-free symlink
SUPPORT_NAMES := ofxsCore ofxsImageEffect ofxsInteract ofxsLog ofxsMultiThread \
                 ofxsParams ofxsProperty ofxsPropertyValidation
SUPPORT_OBJ := $(addprefix $(OBJDIR)/support_,$(addsuffix .o,$(SUPPORT_NAMES)))

HEADERS := src/MatrixMath.hpp src/ColorScience.hpp src/ColorTransfer.inl \
           src/ChromaTriParams.hpp src/ChromaTriPlugin.hpp src/TriangleInteract.hpp

TEST_BIN   := build/test_math_and_color
TEST_METAL := build/test_metal_kernel
TEST_HOST  := build/test_ofx_host

.PHONY: all test test-metal test-host check bundle install clean help

all: $(BINARY)

help:
	@sed -n '2,14p' Makefile

# -----------------------------------------------------------------------------
# Metal shader: compile offline, then embed the .metallib into the plugin binary
# (a single self-contained file, no bundle-relative path look-ups at runtime).
# -----------------------------------------------------------------------------
build/MetalKernel.air: src/MetalKernel.metal src/ColorTransfer.inl
	@mkdir -p build
	xcrun -sdk macosx metal -Wall -Wextra -fno-fast-math -Isrc -c $< -o $@

build/TriMatrixKernels.metallib: build/MetalKernel.air
	xcrun -sdk macosx metallib $< -o $@

build/MetalLibrary.inc: build/TriMatrixKernels.metallib
	xxd -i -n CTM_METALLIB $< > $@
	@echo "embedded metallib: $$(wc -c < $<) bytes"

$(OBJDIR)/%.o: src/%.cpp $(HEADERS)
	@mkdir -p $(OBJDIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# no ARC: the caches are process-lifetime singletons (same as Resolve's sample)
$(OBJDIR)/%.o: src/%.mm $(HEADERS) build/MetalLibrary.inc
	@mkdir -p $(OBJDIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# created at parse time so that make can stat the prerequisites below
$(shell mkdir -p build && ln -sfn "$(RESOLVE_OFX_DIR)/Support" build/sdk)

$(OBJDIR)/support_%.o: build/sdk/Library/%.cpp
	@mkdir -p $(OBJDIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BINARY): $(PLUGIN_OBJ) $(SUPPORT_OBJ)
	@mkdir -p $(BUNDLE)/Contents/MacOS
	$(CXX) $^ -o $@ $(LDFLAGS)
	@printf '<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n<plist version="1.0">\n<dict>\n\t<key>CFBundleIdentifier</key>\n\t<string>io.github.ultrablur.TriMatrix</string>\n\t<key>CFBundleName</key>\n\t<string>TriMatrix</string>\n\t<key>CFBundleVersion</key>\n\t<string>1.0.0</string>\n\t<key>CFBundlePackageType</key>\n\t<string>BNDL</string>\n\t<key>CFBundleExecutable</key>\n\t<string>TriMatrix.ofx</string>\n</dict>\n</plist>\n' > $(BUNDLE)/Contents/Info.plist
	@echo "built $(BINARY)"

bundle: $(BINARY)

# -----------------------------------------------------------------------------
# tests
# -----------------------------------------------------------------------------
$(TEST_BIN): tests/test_math_and_color.cpp $(HEADERS)
	@mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Isrc -Ibuild -o $@ $<

test: $(TEST_BIN) build/TriMatrixKernels.metallib
	@echo "--- unit tests ---"
	./$(TEST_BIN)
	@echo "--- Metal shader compiled cleanly: build/TriMatrixKernels.metallib ---"

$(TEST_METAL): tests/test_metal_kernel.mm src/MetalKernel.mm src/ColorScience.hpp \
               src/MatrixMath.hpp src/ColorTransfer.inl build/MetalLibrary.inc
	@mkdir -p build
	$(CXX) -std=c++17 -O2 -Isrc -Ibuild -o $@ tests/test_metal_kernel.mm src/MetalKernel.mm \
	       -framework Metal -framework Foundation

test-metal: $(TEST_METAL)
	./$(TEST_METAL)

$(TEST_HOST): tests/test_ofx_host.cpp $(BINARY)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -O1 -g -o $@ tests/test_ofx_host.cpp

test-host: $(TEST_HOST) $(BINARY)
	./$(TEST_HOST) "$(BINARY)"

check: test test-metal test-host

install: $(BINARY)
	@if [ -w /Library/OFX/Plugins ]; then \
	    cp -fr $(BUNDLE) /Library/OFX/Plugins/ && echo "installed to /Library/OFX/Plugins"; \
	else \
	    echo "no write access, run:"; \
	    echo "  sudo rm -rf \"/Library/OFX/Plugins/$(BUNDLE)\""; \
	    echo "  sudo cp -fr \"$(BUNDLE)\" /Library/OFX/Plugins/"; \
	fi

clean:
	rm -rf build $(BUNDLE)
