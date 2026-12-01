/* koreader.c — see koreader.h. */
#define _GNU_SOURCE
#include "koreader.h"
#include "exec.h"
#include "paths.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

const char *koreader_dir(void)
{
    return kl_env("KINDLING_KOREADER", "/opt/koreader");
}

int koreader_available(const char *dir)
{
    char p[PATH_MAX];
    struct stat st;
    if (kl_snprintf(p, sizeof p, "%s/luajit", dir) < 0 || stat(p, &st) < 0 ||
        !S_ISREG(st.st_mode) || access(p, X_OK) < 0)
        return 0;
    if (kl_snprintf(p, sizeof p, "%s/reader.lua", dir) < 0 || stat(p, &st) < 0 ||
        !S_ISREG(st.st_mode))
        return 0;
    return 1;
}

static void mkdir_p(const char *path)
{
    char tmp[PATH_MAX];
    if (kl_strlcpy(tmp, path, sizeof tmp))
        return;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

/* Keep only the last KL_KOREADER_LOG_MAX bytes of the log. */
static void trim_log(const char *path)
{
    struct stat st;
    if (stat(path, &st) < 0 || st.st_size <= KL_KOREADER_LOG_MAX)
        return;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return;
    char *buf = malloc(KL_KOREADER_LOG_MAX);
    ssize_t got = -1;
    if (buf && lseek(fd, st.st_size - KL_KOREADER_LOG_MAX, SEEK_SET) >= 0) {
        got = 0;
        while (got < KL_KOREADER_LOG_MAX) {
            ssize_t r = read(fd, buf + got, (size_t)(KL_KOREADER_LOG_MAX - got));
            if (r <= 0)
                break;
            got += r;
        }
    }
    close(fd);
    if (got > 0)
        kl_write_file_atomic(path, buf, (size_t)got);
    free(buf);
}

/* Unlink every non-directory entry of dirpath whose name starts with prefix
 * ("" = all). Never recurses, never follows symlinks (a symlink itself is
 * removed). Returns the number of entries removed. */
static int remove_entries(const char *dirpath, const char *prefix)
{
    DIR *d = opendir(dirpath);
    if (!d)
        return 0;
    size_t plen = strlen(prefix);
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") ||
            strncmp(e->d_name, prefix, plen) != 0)
            continue;
        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) < 0 || S_ISDIR(st.st_mode))
            continue;
        if (unlinkat(dirfd(d), e->d_name, 0) == 0) {
            fprintf(stderr, "kindling-launcher: removed stale KOReader OTA file %s/%s (%lld bytes)\n",
                    dirpath, e->d_name, (long long)st.st_size);
            n++;
        }
    }
    closedir(d);
    return n;
}

int koreader_cleanup(const char *dir, const char *ko_home)
{
    char p[PATH_MAX];
    int n = 0;
    if (dir && *dir)
        n += remove_entries(dir, "rcksum-");
    if (ko_home && *ko_home && kl_snprintf(p, sizeof p, "%s/ota", ko_home) == 0)
        n += remove_entries(p, "");
    return n;
}

static void child_exec(const char *dir, const char *ko_home, const char *log, const char *file)
    __attribute__((noreturn));
static void child_exec(const char *dir, const char *ko_home, const char *log, const char *file)
{
    /* Undo the launcher's signal setup (SIG_IGN survives exec). */
    for (int s = 1; s < NSIG; s++)
        if (s != SIGKILL && s != SIGSTOP)
            signal(s, SIG_DFL);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    setsid();

    int in = open("/dev/null", O_RDONLY);
    if (in >= 0) {
        dup2(in, 0);
        if (in > 0)
            close(in);
    }
    int out = log ? open(log, O_WRONLY | O_CREAT | O_APPEND, 0644) : -1;
    if (out < 0)
        out = open("/dev/null", O_WRONLY);
    if (out >= 0) {
        dup2(out, 1);
        dup2(out, 2);
        if (out > 2)
            close(out);
    }
    if (chdir(dir) < 0)
        _exit(127);

    char fonts[PATH_MAX];
    kl_snprintf(fonts, sizeof fonts, "%s/fonts", kl_storage_root());
    setenv("LC_ALL", "en_US.UTF-8", 1);
    setenv("KOREADER_DIR", dir, 1);
    setenv("KO_HOME", ko_home, 1);
    setenv("KO_DONT_GRAB_INPUT", "1", 1);
    setenv("STARDICT_DATA_DIR", "data/dict", 1);
    setenv("EXT_FONT_DIR", fonts, 1);
    /* Don't leak our own overrides into KOReader. */
    unsetenv("KINDLE_FB_DEV");

    char *const argv[] = {"./luajit", "reader.lua", (char *)file, NULL};
    execv("./luajit", argv);
    fprintf(stderr, "kindling-launcher: exec %s/luajit: %s\n", dir, strerror(errno));
    _exit(127);
}

static int run_once(const char *dir, const char *ko_home, const char *log, const char *file)
{
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0)
        child_exec(dir, ko_home, log, file);

    int status = 0;
    if (kl_wait_child(pid, &status) < 0) /* SIGTERM to the launcher: KOReader too */
        return -1;
    /* KOReader is its own session/process-group leader: clean up anything it
     * left behind (koreader.sh does `killall reader.lua` for the same reason). */
    kill(-pid, SIGTERM);
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return -1;
}

int koreader_launch_in(const char *dir, const char *ko_home, const char *filepath)
{
    if (!dir || !filepath || !koreader_available(dir))
        return -1;
    char log[PATH_MAX];
    const char *logp = NULL;
    if (ko_home && *ko_home) {
        mkdir_p(ko_home);
        if (kl_snprintf(log, sizeof log, "%s/crash.log", ko_home) == 0)
            logp = log;
    }
    koreader_cleanup(dir, ko_home);
    int rc = KL_KOREADER_RESTART;
    for (int i = 0; rc == KL_KOREADER_RESTART && !kl_quit_requested && i <= KL_KOREADER_MAX_RESTARTS; i++) {
        if (logp)
            trim_log(logp); /* before every (re)start */
        rc = run_once(dir, ko_home ? ko_home : dir, logp, filepath);
    }
    if (logp)
        trim_log(logp); /* don't leave a runaway log on the storage until next time */
    return rc;
}

int koreader_launch(const char *filepath)
{
    char home[PATH_MAX];
    kl_snprintf(home, sizeof home, "%s/koreader", kl_kindling_dir());
    return koreader_launch_in(koreader_dir(), home, filepath);
}

void koreader_strerror(int rc, char *buf, size_t n)
{
    if (rc == 0)
        kl_strlcpy(buf, "OK", n);
    else if (rc < 0)
        snprintf(buf, n, "KOReader is not installed (%s/luajit and reader.lua are missing) "
                         "or could not be started.", koreader_dir());
    else if (rc == 127)
        kl_strlcpy(buf, "KOReader could not be started (missing binary, interpreter or shared "
                        "library). See kindling/koreader/crash.log.", n);
    else if (rc > 128)
        snprintf(buf, n, "KOReader crashed (signal %d). See kindling/koreader/crash.log.", rc - 128);
    else
        snprintf(buf, n, "KOReader exited with error code %d. See kindling/koreader/crash.log.", rc);
}
