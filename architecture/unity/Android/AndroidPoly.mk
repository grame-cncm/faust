#### Shared library for Unity Polyphonic Plugin ####

LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)

LOCAL_MODULE            := libFaustPlugin_$(FILE)
LOCAL_SRC_FILES         := $(LOCAL_PATH)/$(FILE).cpp
LOCAL_CPPFLAGS          := -frtti -fexceptions -DPOLY
# armeabi-v7a keeps -ffast-math: without it, clang does not vectorize
# floating-point loops with NEON, whose arithmetic flushes denormals.
# The other ABIs are compiled without it, under the execution contract
# of the Faust compiler (see faustoptflags).
ifeq ($(TARGET_ARCH_ABI),armeabi-v7a)
LOCAL_CFLAGS            := -O3 -ffast-math -fPIC
else
LOCAL_CFLAGS            := -O3 -fno-math-errno -fno-trapping-math -ffp-contract=fast -fPIC
endif
LOCAL_LDLIBS            := -latomic

include $(BUILD_SHARED_LIBRARY)
