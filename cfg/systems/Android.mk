# Options for Android, built by android/build-native.sh with UNAME_S=Android.

# Video is captured from the cameras and rendered by the app instead of X11 (android_video.c).
VIDEO_LIBS = openal vpx
OBJ += android_video.o
LDFLAGS += -lcamera2ndk -lmediandk -landroid -llog
