LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := usc
LOCAL_SRC_FILES := ../../../../../core/usc.cpp usc_jni.cpp aaudio_out.cpp
LOCAL_C_INCLUDES := $(LOCAL_PATH)/../../../../../core
LOCAL_CPPFLAGS := -std=c++17 -O2 -fexceptions -Wall
LOCAL_LDLIBS := -laaudio -llog
LOCAL_LDFLAGS := -Wl,-z,max-page-size=16384
include $(BUILD_SHARED_LIBRARY)
