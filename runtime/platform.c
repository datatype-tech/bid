#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* accept4 */
#endif
#include "runtime.h"
#include "net.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static int32_t system_error(const char *operation) {
    bid_fail("%s: %s", operation, strerror(errno));
    return 0;
}

/* Create descriptors with close-on-exec already set. A process started
   concurrently must not inherit a stream between open() and F_SETFD. */
static FILE *open_text(const char *path, const char *mode) {
    int flags = *mode == 'r' ? O_RDONLY : O_WRONLY | O_CREAT | (*mode == 'a' ? O_APPEND : O_TRUNC);
    int fd = open(path, flags | O_CLOEXEC, 0666);
    if (fd < 0) return NULL;
    FILE *file = fdopen(fd, mode);
    if (!file) {
        int reason = errno;
        close(fd);
        errno = reason;
    }
    return file;
}

static const char *text_value(const char *data, size_t length) {
    if (memchr(data, '\0', length) || !bid_utf8(data)) {
        bid_fail("expected UTF-8 text without NUL bytes");
        return "";
    }
    return bid_copy(data, length);
}

typedef struct {
    FILE *file;
    bool owned;
    bool readable;
} Stream;

static Stream *standard_stream(unsigned id, FILE *file) {
    static _Thread_local Stream streams[3];
    streams[id] = (Stream){.file = file, .readable = id == 0};
    return &streams[id];
}

void *bid_io_stdin(void) {
    return standard_stream(0, stdin);
}

void *bid_io_stdout(void) {
    return standard_stream(1, stdout);
}

void *bid_io_stderr(void) {
    return standard_stream(2, stderr);
}

static void cleanup_stream(void *handle) {
    Stream *stream = handle;
    if (stream->file) fclose(stream->file);
}

void *bid_io_open(const char *path, const char *mode) {
    bid_clear_error();
    if (strcmp(mode, "r") && strcmp(mode, "w") && strcmp(mode, "a")) {
        bid_fail("open expects mode r, w or a");
        return NULL;
    }
    FILE *file = open_text(path, mode);
    if (!file) {
        system_error("open");
        return NULL;
    }
    Stream *stream = bid_alloc(sizeof(*stream));
    stream->file = file;
    stream->owned = true;
    stream->readable = *mode == 'r';
    bid_cleanup(cleanup_stream, stream);
    return stream;
}

static FILE *checked_file(Stream *stream, bool readable) {
    bid_clear_error();
    if (!stream || !stream->file) {
        bid_fail("invalid or closed stream");
    } else if (stream->readable != readable) {
        bid_fail("stream is not %s", readable ? "readable" : "writable");
    } else {
        return stream->file;
    }
    return NULL;
}

static const char *read_text(FILE *file, bool line) {
    char *buffer = NULL;
    size_t capacity = 0;
    /* NUL cannot occur in Bid strings. getdelim includes the delimiter, so
       text_value also catches a NUL before the end of a file. */
    ssize_t bytes = getdelim(&buffer, &capacity, line ? '\n' : '\0', file);
    const char *result = "";
    if (ferror(file) || (bytes < 0 && !feof(file))) {
        system_error("read");
    } else if (bytes > 0) {
        if (line && buffer[bytes - 1] == '\n') {
            buffer[--bytes] = 0;
            if (bytes && buffer[bytes - 1] == '\r') buffer[--bytes] = 0;
        }
        result = text_value(buffer, (size_t)bytes);
    }
    free(buffer);
    return result;
}

const char *bid_io_read(void *handle) {
    FILE *file = checked_file(handle, true);
    return file ? read_text(file, true) : "";
}

const char *bid_io_read_line(void) {
    return bid_io_read(bid_io_stdin());
}

int32_t bid_io_put(void *handle, const char *text) {
    FILE *file = checked_file(handle, false);
    if (!file) return 0;
    return fputs(text, file) == EOF ? system_error("write") : 1;
}

int32_t bid_io_flush(void *handle) {
    FILE *file = checked_file(handle, false);
    if (!file) return 0;
    return fflush(file) ? system_error("flush") : 1;
}

int32_t bid_io_write(const char *text) {
    return bid_io_put(bid_io_stdout(), text);
}

int32_t bid_io_write_error(const char *text) {
    return bid_io_put(bid_io_stderr(), text);
}

int32_t bid_io_eof(void *handle) {
    FILE *file = checked_file(handle, true);
    return file && feof(file);
}

int32_t bid_io_close(void *handle) {
    Stream *stream = handle;
    bid_clear_error();
    if (!stream || !stream->file || !stream->owned) {
        bid_fail("cannot close invalid, closed or standard stream");
        return 0;
    }
    FILE *file = stream->file;
    stream->file = NULL;
    return fclose(file) ? system_error("close") : 1;
}

const char *bid_fs_read(const char *path) {
    bid_clear_error();
    FILE *file = open_text(path, "r");
    if (!file) {
        system_error("open");
        return "";
    }
    const char *result = read_text(file, false);
    if (fclose(file)) {
        system_error("close");
        return "";
    }
    return result;
}

static int32_t write_file(const char *path, const char *text, const char *mode) {
    bid_clear_error();
    FILE *file = open_text(path, mode);
    if (!file) return system_error("open");
    int32_t ok = fputs(text, file) == EOF ? system_error("write") : 1;
    return fclose(file) ? system_error("close") : ok;
}

int32_t bid_fs_write(const char *path, const char *text) {
    return write_file(path, text, "w");
}

int32_t bid_fs_append(const char *path, const char *text) {
    return write_file(path, text, "a");
}

static int32_t check_path(const char *path, bool directory) {
    bid_clear_error();
    struct stat info;
    if (!stat(path, &info)) return !directory || S_ISDIR(info.st_mode);
    if (errno == ENOENT || errno == ENOTDIR) return 0;
    return system_error("stat");
}

int32_t bid_fs_exists(const char *path) {
    return check_path(path, false);
}

int32_t bid_fs_is_dir(const char *path) {
    return check_path(path, true);
}

static bool push_text(void *list, const char *text) {
    if (!bid_utf8(text)) {
        bid_fail("expected UTF-8 text");
        return false;
    }
    return bid_collections_push_str(list, bid_copy(text, strlen(text)));
}

void *bid_fs_list(const char *path) {
    bid_clear_error();
    void *list = bid_collections_create();
    DIR *dir = opendir(path);
    if (!dir) {
        system_error("opendir");
        return list;
    }
    bool ok = true;
    while (ok) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno) ok = system_error("readdir");
            break;
        }
        const char *name = entry->d_name;
        if (strcmp(name, ".") && strcmp(name, "..")) ok = push_text(list, name);
    }
    if (closedir(dir)) ok = system_error("closedir");
    return ok ? list : bid_collections_create();
}

int32_t bid_fs_mkdir(const char *path) {
    bid_clear_error();
    return mkdir(path, 0777) ? system_error("mkdir") : 1;
}

int32_t bid_fs_remove(const char *path) {
    bid_clear_error();
    return remove(path) ? system_error("remove") : 1;
}

int32_t bid_fs_rename(const char *from, const char *to) {
    bid_clear_error();
    return rename(from, to) ? system_error("rename") : 1;
}

const char *bid_fs_cwd(void) {
    bid_clear_error();
    for (size_t size = 256; size <= SIZE_MAX / 2; size *= 2) {
        char *path = malloc(size);
        if (!path) break;
        if (getcwd(path, size)) {
            const char *result = text_value(path, strlen(path));
            free(path);
            return result;
        }
        int reason = errno;
        free(path);
        if (reason != ERANGE) {
            errno = reason;
            break;
        }
    }
    system_error("getcwd");
    return "";
}

/* Work in a fresh buffer. Keep unresolved leading .. components of a relative
   path, but never move above / or cancel one .. against another. */
static char *normalize_path(const char *base, const char *path) {
    size_t prefix = *path == '/' ? 0 : strlen(base);
    char *text = bid_alloc(prefix + strlen(path) + 3);
    if (prefix) {
        memcpy(text, base, prefix);
        text[prefix++] = '/';
    }
    strcpy(text + prefix, path);
    size_t root = text[0] == '/', used = root;
    for (size_t i = root; text[i];) {
        if (text[i] == '/') {
            i++;
            continue;
        }
        size_t start = i;
        while (text[i] && text[i] != '/') i++;
        size_t length = i - start;
        if (length == 1 && text[start] == '.') continue;
        if (length == 2 && !memcmp(text + start, "..", 2)) {
            if (used == root && root) continue;
            size_t prev = used;
            while (prev > root && text[prev - 1] != '/') prev--;
            if (used > root && (used - prev != 2 || memcmp(text + prev, "..", 2))) {
                used = prev > root ? prev - 1 : root;
                continue;
            }
        }
        if (used > root) text[used++] = '/';
        memmove(text + used, text + start, length);
        used += length;
    }
    if (!used) text[used++] = '.';
    text[used] = 0;
    return text;
}

const char *bid_path_join(const char *base, const char *path) {
    return normalize_path(base, path);
}

const char *bid_path_normalize(const char *path) {
    return normalize_path("", path);
}

const char *bid_path_basename(const char *path) {
    const char *normal = bid_path_normalize(path);
    const char *slash = strrchr(normal, '/');
    return slash && slash[1] ? slash + 1 : normal;
}

const char *bid_path_dirname(const char *path) {
    char *normal = normalize_path("", path);
    char *slash = strrchr(normal, '/');
    if (!slash) return ".";
    if (slash == normal) return "/";
    *slash = 0;
    return normal;
}

int32_t bid_path_is_absolute(const char *path) {
    return *path == '/';
}

static double clock_seconds(clockid_t id, double start) {
    bid_clear_error();
    struct timespec value;
    if (clock_gettime(id, &value)) {
        system_error("clock_gettime");
        return 0;
    }
    double now = (double)value.tv_sec + (double)value.tv_nsec / 1e9;
    if (id == CLOCK_MONOTONIC && !(start >= 0 && start <= now)) {
        bid_fail("expected a past monotonic clock reading");
        return 0;
    }
    return now - start;
}

double bid_time_now(void) {
    return clock_seconds(CLOCK_REALTIME, 0);
}

double bid_time_monotonic(void) {
    return clock_seconds(CLOCK_MONOTONIC, 0);
}

double bid_time_elapsed(double start) {
    return clock_seconds(CLOCK_MONOTONIC, start);
}

double bid_time_duration(double start, double end) {
    bid_clear_error();
    double duration = end - start;
    if (!isfinite(duration) || duration < 0) {
        bid_fail("expected a finite nonnegative duration");
        return 0;
    }
    return duration;
}

int32_t bid_time_sleep(double seconds) {
    bid_clear_error();
    if (!(seconds >= 0 && seconds <= INT32_MAX)) {
        bid_fail("invalid sleep duration");
        return 0;
    }
    time_t whole = (time_t)seconds;
    struct timespec delay = {whole, (long)((seconds - (double)whole) * 1e9)};
    while (nanosleep(&delay, &delay)) {
        if (errno != EINTR) return system_error("nanosleep");
    }
    return 1;
}

/* A full-period 64-bit linear congruential generator. Mix the high word into
   the low word so small power-of-two ranges don't just use the lowest bits.
   This stream is for reproducible examples and simulations only. */
static _Thread_local uint64_t random_state;

void bid_random_seed(int64_t seed) {
    random_state = (uint64_t)seed;
}

static uint64_t random_word(void) {
    random_state = random_state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return random_state ^ (random_state >> 32);
}

int32_t bid_random_next(void) {
    return (int32_t)(random_word() >> 33);
}

double bid_random_unit(void) {
    return (double)(random_word() >> 11) * 0x1p-53;
}

int64_t bid_random_range(int64_t low, int64_t high) {
    bid_clear_error();
    if (low >= high) {
        bid_fail("random range requires low < high");
        return 0;
    }
    uint64_t width = (uint64_t)high - (uint64_t)low;
    /* Reject the short prefix so all residues have equal weight. */
    uint64_t threshold = (0u - width) % width;
    uint64_t word;
    do {
        word = random_word();
    } while (word < threshold);
    uint64_t offset = word % width;
    /* Even when width spans nearly 2^64, one distance fits in int64_t. */
    if (offset <= INT64_MAX) return low + (int64_t)offset;
    return high - (int64_t)(width - offset);
}

const char *bid_random_secure_hex(int64_t bytes) {
    bid_clear_error();
    if (bytes < 0 || bytes > 16 * 1024 * 1024) {
        bid_fail("secure_hex size must be between 0 and 16777216 bytes");
        return "";
    }
    size_t size = (size_t)bytes;
    char *text = bid_alloc(2 * size + 1);
    /* Fill the same block used for the result, then expand backwards. Never
       substitute the seedable generator if the operating system call fails. */
    for (size_t used = 0; used < size;) {
        ssize_t count = getrandom(text + used, size - used, 0);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            if (count < 0) system_error("getrandom");
            else bid_fail("getrandom returned no data");
            memset(text, 0, used);
            return "";
        }
        used += (size_t)count;
    }
    static const char digits[] = "0123456789abcdef";
    while (size) {
        size--;
        unsigned byte = (unsigned char)text[size];
        text[2 * size] = digits[byte >> 4];
        text[2 * size + 1] = digits[byte & 15];
    }
    return text;
}

static void cleanup_socket(void *handle) {
    Socket *endpoint = handle;
    if (endpoint->fd >= 0) close(endpoint->fd);
}

Socket *bid_new_socket(int fd, bool listening) {
    Socket *endpoint = bid_alloc(sizeof(*endpoint));
    endpoint->fd = fd;
    endpoint->listening = listening;
    bid_cleanup(cleanup_socket, endpoint);
    return endpoint;
}

static Socket *checked_socket(Socket *endpoint) {
    bid_clear_error();
    if (!endpoint || endpoint->fd < 0) {
        bid_fail("invalid or closed socket");
        return NULL;
    }
    return endpoint;
}

static int socket_fd(Socket *endpoint, bool listening) {
    if (!checked_socket(endpoint)) return -1;
    if (endpoint->listening != listening) {
        bid_fail("expected a %s socket", listening ? "listening" : "connected");
        return -1;
    }
    return endpoint->fd;
}

static Socket *open_socket(const char *host, int64_t port, bool listening) {
    bid_clear_error();
    if (!*host || port < (listening ? 0 : 1) || port > 65535) {
        bid_fail("invalid TCP address or port");
        return NULL;
    }
    char service[6];
    snprintf(service, sizeof(service), "%u", (unsigned)port);
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM,
                             .ai_flags = AI_NUMERICSERV};
    struct addrinfo *addresses = NULL;
    int error = getaddrinfo(host, service, &hints, &addresses);
    if (error) {
        bid_fail("resolve: %s", gai_strerror(error));
        return NULL;
    }
    Socket *endpoint = NULL;
    int last_error = EADDRNOTAVAIL;
    for (struct addrinfo *a = addresses; a; a = a->ai_next) {
        int fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
        if (fd < 0) {
            last_error = errno;
            continue;
        }
        bool ok = listening ? !bind(fd, a->ai_addr, a->ai_addrlen) && !listen(fd, SOMAXCONN)
                            : !connect(fd, a->ai_addr, a->ai_addrlen);
        if (ok) {
            endpoint = bid_new_socket(fd, listening);
            last_error = 0;
            break;
        }
        last_error = errno;
        close(fd);
    }
    freeaddrinfo(addresses);
    if (last_error) {
        errno = last_error;
        system_error(listening ? "listen" : "connect");
    }
    return endpoint;
}

void *bid_net_listen(const char *host, int64_t port) {
    return open_socket(host, port, true);
}

void *bid_net_connect(const char *host, int64_t port) {
    return open_socket(host, port, false);
}

void *bid_net_accept(void *handle) {
    int fd = socket_fd(handle, true);
    if (fd < 0) return NULL;
    int client;
    do {
        client = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
    } while (client < 0 && errno == EINTR);
    if (client < 0) {
        system_error("accept");
        return NULL;
    }
    return bid_new_socket(client, false);
}

static bool local_address(void *handle, struct sockaddr_storage *addr, socklen_t *length) {
    Socket *endpoint = checked_socket(handle);
    if (!endpoint) return false;
    if (getsockname(endpoint->fd, (struct sockaddr *)addr, length)) {
        return system_error("getsockname");
    }
    return true;
}

int32_t bid_net_port(void *handle) {
    struct sockaddr_storage addr;
    socklen_t length = sizeof(addr);
    if (!local_address(handle, &addr, &length)) return 0;
    if (addr.ss_family == AF_INET) {
        struct sockaddr_in ipv4;
        memcpy(&ipv4, &addr, sizeof(ipv4));
        return ntohs(ipv4.sin_port);
    }
    struct sockaddr_in6 ipv6;
    memcpy(&ipv6, &addr, sizeof(ipv6));
    return ntohs(ipv6.sin6_port);
}

const char *bid_net_address(void *handle) {
    struct sockaddr_storage addr;
    socklen_t length = sizeof(addr);
    if (!local_address(handle, &addr, &length)) return "";
    char host[128];
    int error = getnameinfo((struct sockaddr *)&addr, length, host, sizeof(host), NULL, 0,
                            NI_NUMERICHOST);
    if (error) {
        bid_fail("getnameinfo: %s", gai_strerror(error));
        return "";
    }
    return bid_copy(host, strlen(host));
}

int32_t bid_net_send(void *handle, const char *text) {
    int fd = socket_fd(handle, false);
    if (fd < 0) return 0;
    size_t size = strlen(text);
    while (size) {
        ssize_t n = send(fd, text, size, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return system_error("send");
        if (!n) {
            bid_fail("socket closed while sending");
            return 0;
        }
        text += n;
        size -= (size_t)n;
    }
    return 1;
}

const char *bid_net_receive(void *handle, int64_t bytes) {
    int fd = socket_fd(handle, false);
    if (fd < 0) return "";
    if (bytes < 0 || bytes > 16 * 1024 * 1024) {
        bid_fail("receive size must be between 0 and 16777216 bytes");
        return "";
    }
    char *data = malloc((size_t)bytes + 1);
    if (!data) {
        system_error("receive");
        return "";
    }
    size_t used = 0;
    while (used < (size_t)bytes) {
        ssize_t n = recv(fd, data + used, (size_t)bytes - used, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            system_error("receive");
            free(data);
            return "";
        }
        if (!n) break;
        used += (size_t)n;
    }
    data[used] = 0;
    const char *result = text_value(data, used);
    free(data);
    return result;
}

int32_t bid_net_close(void *handle) {
    Socket *endpoint = checked_socket(handle);
    if (!endpoint) return 0;
    int fd = endpoint->fd;
    endpoint->fd = -1;
    return close(fd) ? system_error("close socket") : 1;
}

int32_t bid_process_argc(void) {
    return bid_argc;
}

const char *bid_process_arg(int64_t index) {
    bid_clear_error();
    if (index < 0 || index >= bid_argc) {
        bid_fail("argument index out of range");
        return "";
    }
    return text_value(bid_argv[index], strlen(bid_argv[index]));
}

void *bid_process_args(void) {
    bid_clear_error();
    void *list = bid_collections_create();
    for (int i = 1; i < bid_argc; i++) {
        if (!push_text(list, bid_argv[i])) return bid_collections_create();
    }
    return list;
}

const char *bid_process_env(const char *name) {
    bid_clear_error();
    const char *value = getenv(name);
    if (!value) {
        bid_fail("environment variable is not set");
        return "";
    }
    return text_value(value, strlen(value));
}

int32_t bid_process_run(const char *executable, void *list) {
    bid_clear_error();
    size_t count = bid_list_count(list);
    if (count > SIZE_MAX / sizeof(char *) - 2) {
        bid_fail("too many arguments");
        return -1;
    }
    char **args = malloc((count + 2) * sizeof(*args));
    if (!args) {
        system_error("arguments");
        return -1;
    }
    args[0] = (char *)executable;
    for (size_t i = 0; i < count; i++) {
        args[i + 1] = (char *)bid_list_item(list, i);
    }
    args[count + 1] = NULL;

    if (fflush(NULL)) {
        system_error("flush");
        free(args);
        return -1;
    }
    pid_t child;
    int error = posix_spawnp(&child, executable, NULL, NULL, args, environ);
    free(args);
    if (error) {
        bid_fail("start process: %s", strerror(error));
        return -1;
    }
    int status;
    while (waitpid(child, &status, 0) < 0) {
        if (errno == EINTR) continue;
        system_error("waitpid");
        return -1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    bid_fail("child process terminated by signal %d", WTERMSIG(status));
    return -1;
}
