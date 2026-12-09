#include "objstore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>

static int ensure_dir(const char *path) {
    if (mkdir(path, 0755) == 0 || errno == EEXIST) {
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) return 0;
    }
    return -1;
}

/* mkdir -p：逐级创建 path 上的所有目录。 */
static int mkdir_p(const char *path) {
    char tmp[1200];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (ensure_dir(tmp) != 0) return -1;
            *p = '/';
        }
    }
    return ensure_dir(tmp);
}

/* key 安全：非空、不以 '/' 开头、不含空段或 ".." 段。 */
static int key_safe(const char *key) {
    if (!key || !*key || key[0] == '/') return 0;
    const char *p = key;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t seg = slash ? (size_t)(slash - p) : strlen(p);
        if (seg == 0 || (seg == 2 && strncmp(p, "..", 2) == 0)) return 0;
        if (!slash) break;
        p = slash + 1;
    }
    return 1;
}

int os_init(os_store_t *s, const char *root) {
    if (!s || !root || !*root) return -1;
    memset(s, 0, sizeof(*s));
    if (snprintf(s->root, sizeof(s->root), "%s", root) >= (int)sizeof(s->root))
        return -1;
    return ensure_dir(s->root) == 0 ? 0 : -1;
}

static int object_path(const os_store_t *s, const char *bucket, const char *key,
                       char *out, size_t outsz) {
    if (!s || !bucket || !*bucket || !key_safe(key)) return -1;
    int n = snprintf(out, outsz, "%s/%s/%s", s->root, bucket, key);
    return (n < 0 || (size_t)n >= outsz) ? -1 : 0;
}

int os_put(const os_store_t *s, const char *bucket, const char *key,
           const void *data, size_t len) {
    if (!s || (data == NULL && len != 0)) return -1;
    char path[1200], tmp[1280], parent[1200];
    if (object_path(s, bucket, key, path, sizeof(path)) != 0) return -1;

    snprintf(parent, sizeof(parent), "%s", path);
    char *last = strrchr(parent, '/');
    if (last) { *last = '\0'; if (mkdir_p(parent) != 0) return -1; }

    int tn = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
    if (tn < 0 || (size_t)tn >= sizeof(tmp)) return -1;

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    const unsigned char *p = data;
    size_t left = len;
    while (left) {
        ssize_t w = write(fd, p, left);
        if (w < 0) { if (errno == EINTR) continue; close(fd); unlink(tmp); return -1; }
        p += (size_t)w;
        left -= (size_t)w;
    }
    if (close(fd) != 0) { unlink(tmp); return -1; }
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

int os_get(const os_store_t *s, const char *bucket, const char *key,
           void *buf, size_t cap, size_t *out_len) {
    char path[1200];
    if (object_path(s, bucket, key, path, sizeof(path)) != 0) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { close(fd); return -1; }
    size_t total = (size_t)st.st_size;
    if (out_len) *out_len = total;
    if (total > cap) { close(fd); return -2; }
    unsigned char *p = buf;
    size_t left = total;
    while (left) {
        ssize_t r = read(fd, p, left);
        if (r < 0) { if (errno == EINTR) continue; close(fd); return -1; }
        if (r == 0) break;
        p += (size_t)r;
        left -= (size_t)r;
    }
    close(fd);
    return left == 0 ? 0 : -1;
}

int os_exists(const os_store_t *s, const char *bucket, const char *key) {
    char path[1200];
    if (object_path(s, bucket, key, path, sizeof(path)) != 0) return 0;
    return access(path, F_OK) == 0;
}

static long count_recursive(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    long n = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char path[1100];
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        struct stat st;
        if (lstat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            long sub = count_recursive(path);
            if (sub < 0) { closedir(d); return -1; }
            n += sub;
        } else if (S_ISREG(st.st_mode)) {
            n++;
        }
    }
    closedir(d);
    return n;
}

long os_count(const os_store_t *s, const char *bucket) {
    if (!s || !bucket) return -1;
    char dir[1100];
    snprintf(dir, sizeof(dir), "%s/%s", s->root, bucket);
    return count_recursive(dir);
}
