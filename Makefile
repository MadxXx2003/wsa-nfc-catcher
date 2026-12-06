NDK_VERSION ?= 27.2.12479018
ANDROID_API ?= 24
HOST_TAG ?= linux-x86_64
NDK_HOME ?= $(ANDROID_HOME)/ndk/$(NDK_VERSION)
TOOLCHAIN := $(NDK_HOME)/toolchains/llvm/prebuilt/$(HOST_TAG)/bin
CXX := $(TOOLCHAIN)/clang++
READELF := $(TOOLCHAIN)/llvm-readelf

MODULE_DIR := build/module
LIB := $(MODULE_DIR)/zygisk/x86_64.so
ZIP := dist/wsa-nfc-catcher.zip

.PHONY: all package verify clean

all: package

$(LIB): module/jni/main.cpp module/jni/zygisk.hpp
	@test -x "$(CXX)" || (echo "Android NDK not found: $(NDK_HOME)" >&2; exit 1)
	mkdir -p "$(dir $(LIB))"
	"$(CXX)" \
		--target=x86_64-linux-android$(ANDROID_API) \
		-std=c++20 -O2 -fPIC -shared \
		-static-libstdc++ \
		-fvisibility=hidden -fno-exceptions -fno-rtti \
		-Wall -Wextra -Werror \
		-I module/jni \
		module/jni/main.cpp \
		-llog \
		-Wl,--no-undefined \
		-Wl,-soname,x86_64.so \
		-o "$(LIB)"

package: $(LIB) module/module.prop module/sepolicy.rule module/action.sh README.md
	mkdir -p dist
	cp module/module.prop module/sepolicy.rule module/action.sh "$(MODULE_DIR)/"
	cp README.md "$(MODULE_DIR)/README.md"
	chmod 0755 "$(MODULE_DIR)/action.sh"
	rm -f "$(ZIP)"
	cd "$(MODULE_DIR)" && zip -r -9 "../../$(ZIP)" module.prop sepolicy.rule action.sh README.md zygisk

verify: package
	"$(READELF)" -h "$(LIB)" | grep -q "Class:.*ELF64"
	"$(READELF)" -h "$(LIB)" | grep -q "Machine:.*X86-64"
	unzip -t "$(ZIP)"

clean:
	rm -rf build dist
