/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright © 2026 The TokTok team.
 */

/*
 * Run toxic inside the app process. We connect stdin and stdout to a pseudo-terminal and read it
 * into the terminal emulator (vterm.c) that chat.tox.toxic.Terminal draws. stderr goes to logcat.
 */
#define _GNU_SOURCE

#include <AL/alc.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <arpa/inet.h>
#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <locale.h>
#include <openssl/x509.h>
#include <poll.h>
#include <pthread.h>
#include <pty.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "android_video.h"
#include "vterm.h"

#define LOG_TAG "toxic"

/* toxic main function. */
int main(int argc, char **argv);

static JavaVM *java_vm;
static jclass terminal_class;
static jmethodID on_screen_changed;
static jmethodID on_video_window;
static jmethodID on_call_audio;

/* Detach exiting threads from Java in the key destructor. */
static pthread_key_t attached_key;

static void detach_thread(void *env)
{
    (void)env;
    (*java_vm)->DetachCurrentThread(java_vm);
}

/* Return the JNIEnv for the current thread, attaching to Java first if needed. */
static JNIEnv *thread_env(void)
{
    JNIEnv *env;

    if ((*java_vm)->GetEnv(java_vm, (void **)&env, JNI_VERSION_1_6) == JNI_OK) {
        return env;
    }

    if ((*java_vm)->AttachCurrentThread(java_vm, &env, NULL) != JNI_OK) {
        return NULL;
    }

    pthread_setspecific(attached_key, env);
    return env;
}

/* Lock for term shared by the reader and UI threads. */
static pthread_mutex_t term_lock = PTHREAD_MUTEX_INITIALIZER;
static Vterm *term;
static _Atomic int master_fd = -1;

static void clear_exception(JNIEnv *env)
{
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
    }
}

/* chat.tox.toxic.Certificates writes trusted CA certificates to this file for curl. */
static char *ca_file;

/* Command line passed from Terminal.start. */
static int toxic_argc;
static char **toxic_argv;

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved)
{
    (void)reserved;
    JNIEnv *env;

    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) {
        return JNI_ERR;
    }

    const jclass cls = (*env)->FindClass(env, "chat/tox/toxic/Terminal");

    if (cls == NULL) {
        return JNI_ERR;
    }

    java_vm = vm;
    terminal_class = (*env)->NewGlobalRef(env, cls);

    if (terminal_class == NULL) {
        return JNI_ERR;
    }

    on_screen_changed = (*env)->GetStaticMethodID(env, cls, "onScreenChanged", "()V");
    on_video_window = on_screen_changed != NULL
                      ? (*env)->GetStaticMethodID(env, cls, "onVideoWindow", "(IZII)V") : NULL;
    on_call_audio = on_video_window != NULL
                    ? (*env)->GetStaticMethodID(env, cls, "onCallAudio", "(Z)V") : NULL;

    if (on_call_audio == NULL || pthread_key_create(&attached_key, detach_thread) != 0) {
        return JNI_ERR;
    }

    return JNI_VERSION_1_6;
}

static void *run_toxic(void *arg)
{
    (void)arg;
    exit(main(toxic_argc, toxic_argv));
}

static void screen_changed(JNIEnv *env)
{
    if (env != NULL) {
        (*env)->CallStaticVoidMethod(env, terminal_class, on_screen_changed);
        clear_exception(env);
    }
}

static void video_window_changed(Android_Video_Window window, bool shown, uint16_t width, uint16_t height)
{
    JNIEnv *env = thread_env();

    if (env != NULL) {
        (*env)->CallStaticVoidMethod(env, terminal_class, on_video_window, (jint)window, (jboolean)shown,
                                     (jint)width, (jint)height);
        clear_exception(env);
    }
}

static void call_audio_changed(bool on)
{
    JNIEnv *env = thread_env();

    if (env != NULL) {
        (*env)->CallStaticVoidMethod(env, terminal_class, on_call_audio, (jboolean)on);
        clear_exception(env);
    }
}

ALCdevice *__real_alcCaptureOpenDevice(const ALCchar *name, ALCuint frequency, ALCenum format, ALCsizei size);
ALCboolean __real_alcCaptureCloseDevice(ALCdevice *device);

/*
 * build-native.sh links toxic with --wrap for these functions. toxic only opens the microphone
 * during a call, so we use this hook to configure Android call audio.
 */
ALCdevice *__wrap_alcCaptureOpenDevice(const ALCchar *name, ALCuint frequency, ALCenum format, ALCsizei size)
{
    call_audio_changed(true);
    ALCdevice *device = __real_alcCaptureOpenDevice(name, frequency, format, size);

    if (device == NULL) {
        call_audio_changed(false);
    }

    return device;
}

ALCboolean __wrap_alcCaptureCloseDevice(ALCdevice *device)
{
    const ALCboolean closed = __real_alcCaptureCloseDevice(device);

    if (closed) {
        call_audio_changed(false);
    }

    return closed;
}

CURL *__real_curl_easy_init(void);

/*
 * build-native.sh links toxic with --wrap=curl_easy_init to load device certificates on new curl
 * handles. Setting SSL_CERT_FILE fails because AT_SECURE causes OpenSSL to ignore environment
 * variables.
 */
CURL *__wrap_curl_easy_init(void)
{
    CURL *curl = __real_curl_easy_init();

    if (curl != NULL && ca_file != NULL) {
        curl_easy_setopt(curl, CURLOPT_CAINFO, ca_file);
    }

    return curl;
}

char *__real_setlocale(int category, const char *locale);

/*
 * build-native.sh links toxic with --wrap=setlocale. Newer Android names the UTF-8 locale "C".
 * Without this, ncurses treats it as an 8-bit locale and draws each byte of a character separately.
 */
char *__wrap_setlocale(int category, const char *locale)
{
    char *result = __real_setlocale(category, locale);

    // An 8-bit locale has 1 byte per character.
    if (result != NULL && strcmp(result, "C") == 0 && MB_CUR_MAX > 1) {
        return (char *)"C.UTF-8";
    }

    return result;
}

/*
 * Check whether toxic is at its password prompt. It reads stdin in canonical mode with echo
 * disabled, while ncurses disables canonical mode as well. We query termios directly because
 * bionic inlines tcsetattr into ioctl, so --wrap=tcsetattr would miss it.
 */
static bool is_password_prompt(bool *canonical)
{
    struct termios tio;

    if (master_fd < 0 || tcgetattr(STDIN_FILENO, &tio) != 0) {
        if (canonical != NULL) {
            *canonical = false;
        }

        return false;
    }

    const bool canon = (tio.c_lflag & ICANON) != 0;

    if (canonical != NULL) {
        *canonical = canon;
    }

    return canon && (tio.c_lflag & ECHO) == 0;
}

/* Copy a Java string or return NULL. */
static char *string_of(JNIEnv *env, jstring string)
{
    const char *chars = (*env)->GetStringUTFChars(env, string, NULL);

    if (chars == NULL) {
        return NULL;
    }

    char *copy = strdup(chars);
    (*env)->ReleaseStringUTFChars(env, string, chars);
    return copy;
}

/* Pass -b to enable stderr logging to logcat. */
static const char *const fixed_args[] = {"toxic", "-b"};
#define FIXED_ARGS (int)(sizeof(fixed_args) / sizeof(fixed_args[0]))

/*
 * Build argv from fixed_args followed by args. Returns -1 on allocation failure.
 */
static int set_args(JNIEnv *env, jobjectArray args)
{
    const jsize count = (*env)->GetArrayLength(env, args);
    const int argc = FIXED_ARGS + (int)count;
    char **argv = calloc((size_t)argc + 1, sizeof(char *));

    if (argv == NULL) {
        return -1;
    }

    for (int i = 0; i < argc; ++i) {
        if (i < FIXED_ARGS) {
            argv[i] = strdup(fixed_args[i]);
        } else {
            const jstring arg = (*env)->GetObjectArrayElement(env, args, i - FIXED_ARGS);
            argv[i] = string_of(env, arg);
            (*env)->DeleteLocalRef(env, arg);
        }

        if (argv[i] == NULL) {
            for (int j = 0; j < i; ++j) {
                free(argv[j]);
            }

            free(argv);
            return -1;
        }
    }

    toxic_argc = argc;
    toxic_argv = argv;
    return 0;
}

static int stderr_fd = -1;
static pthread_mutex_t stderr_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t stderr_done = PTHREAD_COND_INITIALIZER;
static bool stderr_running;
static bool stderr_closing;

/* Copy stderr to logcat line by line. */
static void *log_stderr(void *arg)
{
    (void)arg;
    char line[1024];
    size_t length = 0;

    for (;;) {
        char c;
        const ssize_t n = read(stderr_fd, &c, 1);

        if (n < 0 && errno == EINTR) {
            continue;
        }

        if (n <= 0 || c == '\n' || length == sizeof(line) - 1) {
            line[length] = '\0';

            if (length > 0) {
                __android_log_write(ANDROID_LOG_INFO, LOG_TAG, line);
            }

            length = 0;

            if (n <= 0) {
                pthread_mutex_lock(&stderr_lock);
                stderr_running = false;
                pthread_cond_broadcast(&stderr_done);
                pthread_mutex_unlock(&stderr_lock);
                return NULL;
            }
        }

        if (c != '\n') {
            line[length++] = c;
        }
    }
}

static void *read_terminal(void *arg)
{
    (void)arg;
    JNIEnv *env = thread_env();

    if (env == NULL) {
        return NULL;
    }

    uint8_t buf[16384];
    bool was_hidden = false;

    for (;;) {
        bool canonical = false;
        const bool hidden = is_password_prompt(&canonical);

        if (hidden != was_hidden) {
            was_hidden = hidden;
            screen_changed(env);
        }

        // Poll briefly during startup prompts so we notice echo changing right after a prompt is
        // printed. Once ncurses leaves canonical mode, wait without a timeout.
        struct pollfd pfd = {master_fd, POLLIN, 0};
        const int ready = poll(&pfd, 1, canonical ? 50 : -1);

        if (ready == 0 || (ready < 0 && errno == EINTR)) {
            continue;
        }

        if (ready < 0) {
            break;
        }

        const ssize_t length = read(master_fd, buf, sizeof(buf));

        if (length < 0 && errno == EINTR) {
            continue;
        }

        if (length <= 0) {
            break;
        }

        pthread_mutex_lock(&term_lock);
        vterm_write(term, buf, (size_t)length);
        pthread_mutex_unlock(&term_lock);
        was_hidden = is_password_prompt(NULL);
        screen_changed(env);
    }

    __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "terminal closed: %s", strerror(errno));
    return NULL;
}

static int start_thread(void *(*run)(void *))
{
    pthread_t thread;
    const int err = pthread_create(&thread, NULL, run, NULL);

    if (err == 0) {
        pthread_detach(thread);
    }

    return err;
}

JNIEXPORT jboolean JNICALL Java_chat_tox_toxic_Terminal_start(JNIEnv *env, jclass cls, jstring home, jstring cache,
        jobjectArray args, jint rows, jint cols)
{
    (void)cls;

    if (term != NULL) {
        return JNI_TRUE;
    }

    Vterm *new_term = vterm_new(rows, cols);
    char *home_dir = string_of(env, home);
    char *cache_dir = string_of(env, cache);
    char *config_dir = NULL;
    struct winsize size = {(unsigned short)rows, (unsigned short)cols, 0, 0};
    int pty_master = -1;
    int slave_fd = -1;
    int stderr_pipe[2] = {-1, -1};

    if (new_term == NULL || home_dir == NULL || cache_dir == NULL || set_args(env, args) != 0
            || asprintf(&config_dir, "%s/.config", home_dir) < 0
            || asprintf(&ca_file, "%s/cacerts.pem", cache_dir) < 0
            || openpty(&pty_master, &slave_fd, NULL, NULL, &size) != 0
            || pipe2(stderr_pipe, O_CLOEXEC) != 0) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "can't start toxic: %s", strerror(errno));

        if (pty_master >= 0) {
            close(pty_master);
        }

        if (slave_fd >= 0) {
            close(slave_fd);
        }

        vterm_free(new_term);
        free(home_dir);
        free(cache_dir);
        free(config_dir);
        free(ca_file);
        ca_file = NULL;
        return JNI_FALSE;
    }

    fcntl(pty_master, F_SETFD, FD_CLOEXEC);
    term = new_term;
    android_video_set_listener(video_window_changed);
    setenv("HOME", home_dir, 1);
    setenv("XDG_CONFIG_HOME", config_dir, 1);
    setenv("TMPDIR", cache_dir, 1);
    setenv("TERM", "toxic-android", 1);
    setenv("LANG", "C.UTF-8", 1);

    // Received files go to the working directory.
    if (chdir(home_dir) != 0) {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG, "chdir: %s", strerror(errno));
    }

    free(home_dir);
    free(cache_dir);
    free(config_dir);

    stderr_fd = stderr_pipe[0];
    dup2(slave_fd, STDIN_FILENO);
    dup2(slave_fd, STDOUT_FILENO);
    dup2(stderr_pipe[1], STDERR_FILENO);
    master_fd = pty_master;

    if (stderr_pipe[1] > STDERR_FILENO) {
        close(stderr_pipe[1]);
    }

    if (slave_fd > STDERR_FILENO) {
        close(slave_fd);
    }

    if (start_thread(read_terminal) != 0) {
        return JNI_FALSE;
    }

    pthread_mutex_lock(&stderr_lock);
    stderr_running = true;
    pthread_mutex_unlock(&stderr_lock);

    if (start_thread(log_stderr) != 0) {
        pthread_mutex_lock(&stderr_lock);
        stderr_running = false;
        pthread_mutex_unlock(&stderr_lock);
        return JNI_FALSE;
    }

    return start_thread(run_toxic) == 0 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_chat_tox_toxic_Terminal_writeNative(JNIEnv *env, jclass cls, jbyteArray data)
{
    (void)cls;
    const int fd = master_fd;

    if (fd < 0) {
        return;
    }

    const jsize length = (*env)->GetArrayLength(env, data);
    jbyte *bytes = (*env)->GetByteArrayElements(env, data, NULL);

    if (bytes == NULL) {
        return;
    }

    for (jsize done = 0; done < length;) {
        const ssize_t n = write(fd, bytes + done, (size_t)(length - done));

        if (n < 0 && errno != EINTR) {
            break;
        }

        done += n > 0 ? (jsize)n : 0;
    }

    (*env)->ReleaseByteArrayElements(env, data, bytes, JNI_ABORT);
}

JNIEXPORT void JNICALL Java_chat_tox_toxic_Terminal_resize(JNIEnv *env, jclass cls, jint rows, jint cols)
{
    (void)env;
    (void)cls;

    if (term == NULL) {
        return;
    }

    pthread_mutex_lock(&term_lock);
    const int err = vterm_resize(term, rows, cols);
    pthread_mutex_unlock(&term_lock);

    if (err == 0) {
        const struct winsize size = {(unsigned short)rows, (unsigned short)cols, 0, 0};
        ioctl(master_fd, TIOCSWINSZ, &size);
        // Send SIGWINCH manually because the pty is not the controlling terminal.
        kill(getpid(), SIGWINCH);
    }
}

/*
 * Copy the screen row by row into chars (VTERM_CELL_CHARS per cell) and looks (Vterm_Look
 * format). Cells outside the terminal bounds are blank.
 */
JNIEXPORT void JNICALL Java_chat_tox_toxic_Terminal_snapshot(JNIEnv *env, jclass cls, jint rows, jint cols,
        jintArray chars, jintArray looks)
{
    (void)cls;

    const int64_t cells = (int64_t)rows * cols;

    if (term == NULL || rows < 1 || cols < 1
            || cells > (*env)->GetArrayLength(env, chars) / VTERM_CELL_CHARS
            || cells > (*env)->GetArrayLength(env, looks) / 3) {
        return;
    }

    jint *out_chars = (*env)->GetIntArrayElements(env, chars, NULL);
    jint *out_looks = (*env)->GetIntArrayElements(env, looks, NULL);

    if (out_chars != NULL && out_looks != NULL) {
        const Vterm_Look blank = {VTERM_DEFAULT_FG_RGB, VTERM_DEFAULT_BG_RGB, 0};
        pthread_mutex_lock(&term_lock);

        for (int row = 0; row < rows; ++row) {
            for (int col = 0; col < cols; ++col) {
                const int i = row * cols + col;
                const bool inside = row < vterm_rows(term) && col < vterm_cols(term);
                const uint32_t *cell = inside ? vterm_chars(term, row, col) : NULL;
                const Vterm_Look look = inside ? vterm_look(term, row, col) : blank;

                for (int j = 0; j < VTERM_CELL_CHARS; ++j) {
                    out_chars[i * VTERM_CELL_CHARS + j] = cell != NULL ? (jint)cell[j] : j == 0 ? ' ' : 0;
                }

                out_looks[i * 3] = (jint)look.fg;
                out_looks[i * 3 + 1] = (jint)look.bg;
                out_looks[i * 3 + 2] = (jint)look.style;
            }
        }

        pthread_mutex_unlock(&term_lock);
    }

    if (out_chars != NULL) {
        (*env)->ReleaseIntArrayElements(env, chars, out_chars, 0);
    }

    if (out_looks != NULL) {
        (*env)->ReleaseIntArrayElements(env, looks, out_looks, 0);
    }
}

/* Whether OpenSSL can read a DER certificate. OpenSSL ignores a whole CA file if it can't read
 * one of its certificates. */
JNIEXPORT jboolean JNICALL Java_chat_tox_toxic_Terminal_readsCertificate(JNIEnv *env, jclass cls, jbyteArray der)
{
    (void)cls;
    const jsize length = (*env)->GetArrayLength(env, der);
    jbyte *bytes = (*env)->GetByteArrayElements(env, der, NULL);

    if (bytes == NULL) {
        return JNI_FALSE;
    }

    const unsigned char *p = (const unsigned char *)bytes;
    X509 *cert = d2i_X509(NULL, &p, length);
    const jboolean ok = cert != NULL && p == (const unsigned char *)bytes + length;
    X509_free(cert);
    (*env)->ReleaseByteArrayElements(env, der, bytes, JNI_ABORT);
    return ok;
}

/* Check whether address is a literal IPv4 or IPv6 address using the same parser as toxcore. */
JNIEXPORT jboolean JNICALL Java_chat_tox_toxic_Terminal_isIpAddress(JNIEnv *env, jclass cls, jstring address)
{
    (void)cls;
    const char *chars = (*env)->GetStringUTFChars(env, address, NULL);

    if (chars == NULL) {
        return JNI_FALSE;
    }

    struct in_addr v4;

    struct in6_addr v6;
    const bool ok = inet_pton(AF_INET, chars, &v4) == 1 || inet_pton(AF_INET6, chars, &v6) == 1;
    (*env)->ReleaseStringUTFChars(env, address, chars);
    return ok ? JNI_TRUE : JNI_FALSE;
}

/* Whether toxic is waiting at its no-echo password prompt. */
JNIEXPORT jboolean JNICALL Java_chat_tox_toxic_Terminal_isPasswordPrompt(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return is_password_prompt(NULL) ? JNI_TRUE : JNI_FALSE;
}

/*
 * toxic exits via exit() (linked with --wrap=exit). Running static library destructors while
 * Android threads still run causes aborts on destroyed mutexes. Because toxic already saved and
 * cleaned up, we flush stdio and call _exit instead.
 */
_Noreturn void __wrap_exit(int status);

_Noreturn void __wrap_exit(int status)
{
    fflush(NULL);
    pthread_mutex_lock(&stderr_lock);

    if (stderr_running) {
        // Close stderr so log_stderr can flush buffered lines to logcat before we exit.
        if (!stderr_closing) {
            stderr_closing = true;
            close(STDERR_FILENO);
        }

        struct timespec deadline;

        if (clock_gettime(CLOCK_REALTIME, &deadline) == 0) {
            deadline.tv_nsec += 100000000L;

            if (deadline.tv_nsec >= 1000000000L) {
                ++deadline.tv_sec;
                deadline.tv_nsec -= 1000000000L;
            }

            while (stderr_running && pthread_cond_timedwait(&stderr_done, &stderr_lock, &deadline) == 0) {
            }
        }
    }

    pthread_mutex_unlock(&stderr_lock);
    _exit(status);
}

/*
 * Trigger a toxic save and exit by raising SIGINT twice (like double Ctrl+C). Because raise()
 * runs the handler synchronously on this thread, the two signals will not merge.
 */
JNIEXPORT void JNICALL Java_chat_tox_toxic_Terminal_quit(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    raise(SIGINT);
    raise(SIGINT);
}

/* Set or clear the drawing surface for an Android_Video_Window. */
JNIEXPORT void JNICALL Java_chat_tox_toxic_Terminal_setVideoSurface(JNIEnv *env, jclass cls, jint window,
        jobject surface)
{
    (void)cls;

    if (window >= 0 && window < ANDROID_VIDEO_WINDOWS) {
        android_video_set_surface((Android_Video_Window)window,
                                  surface != NULL ? ANativeWindow_fromSurface(env, surface) : NULL);
    }
}
