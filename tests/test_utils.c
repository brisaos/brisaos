#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int tests_run = 0;

#define RUN_TEST(fn)                                                                               \
    do {                                                                                           \
        fn();                                                                                      \
        tests_run++;                                                                               \
        printf("[PASS] %s\n", #fn);                                                                \
    } while (0)

/* Runs bin with argv, capturing stdout into out (if non-NULL). Returns exit code. */
static int run_util(const char *bin, char *const argv[], char *out, size_t out_sz) {
    int pfd[2];
    assert(pipe(pfd) == 0);
    if (out && out_sz > 0) {
        out[0] = '\0';
    }

    fflush(stdout);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[1]);
        execv(bin, argv);
        _exit(127);
    }

    close(pfd[1]);
    size_t pos = 0;
    char drain[256];
    while (1) {
        ssize_t n = read(pfd[0], drain, sizeof(drain));
        if (n <= 0) {
            break;
        }
        if (out && out_sz > 1 && pos + 1 < out_sz) {
            size_t avail = out_sz - 1 - pos;
            size_t copy = (size_t)n < avail ? (size_t)n : avail;
            memcpy(out + pos, drain, copy);
            pos += copy;
            out[pos] = '\0';
        }
    }
    close(pfd[0]);

    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
}

static void test_file_ops_utils(void) {
    char tmpdir[] = "/tmp/brisa_utils_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    char sub[512], f1[512], f2[512], f3[512], sym[512];
    snprintf(sub, sizeof(sub), "%s/a/b", tmpdir);
    snprintf(f1, sizeof(f1), "%s/a/b/one.txt", tmpdir);
    snprintf(f2, sizeof(f2), "%s/a/b/two.txt", tmpdir);
    snprintf(f3, sizeof(f3), "%s/a/moved.txt", tmpdir);
    snprintf(sym, sizeof(sym), "%s/a/link.txt", tmpdir);

    char *mk_argv[] = {"mkdir", "-p", sub, NULL};
    assert(run_util("./build/mkdir", mk_argv, NULL, 0) == 0);

    char *tch_argv[] = {"touch", f1, NULL};
    assert(run_util("./build/touch", tch_argv, NULL, 0) == 0);

    FILE *fp = fopen(f1, "w");
    assert(fp != NULL);
    fputs("line1\nline2\nmatch_me\nline4\n", fp);
    fclose(fp);

    char *ch_argv[] = {"chmod", "0640", f1, NULL};
    assert(run_util("./build/chmod", ch_argv, NULL, 0) == 0);
    struct stat st;
    assert(stat(f1, &st) == 0 && (st.st_mode & 0777) == 0640);

    char *cp_argv[] = {"cp", f1, f2, NULL};
    assert(run_util("./build/cp", cp_argv, NULL, 0) == 0);

    char *ln_argv[] = {"ln", "-s", f2, sym, NULL};
    assert(run_util("./build/ln", ln_argv, NULL, 0) == 0);
    assert(lstat(sym, &st) == 0 && S_ISLNK(st.st_mode));

    char out[2048];
    char *ls_argv[] = {"ls", sub, NULL};
    assert(run_util("./build/ls", ls_argv, out, sizeof(out)) == 0);
    assert(strstr(out, "one.txt") != NULL && strstr(out, "two.txt") != NULL);

    char *cat_argv[] = {"cat", f2, NULL};
    assert(run_util("./build/cat", cat_argv, out, sizeof(out)) == 0);
    assert(strstr(out, "match_me") != NULL);

    char *head_argv[] = {"head", "-n", "2", f2, NULL};
    assert(run_util("./build/head", head_argv, out, sizeof(out)) == 0);
    assert(strcmp(out, "line1\nline2\n") == 0);

    char *tail_argv[] = {"tail", "-n", "2", f2, NULL};
    assert(run_util("./build/tail", tail_argv, out, sizeof(out)) == 0);
    assert(strcmp(out, "match_me\nline4\n") == 0);

    char *grep_argv[] = {"grep", "match_me", f2, NULL};
    assert(run_util("./build/grep", grep_argv, out, sizeof(out)) == 0);
    assert(strcmp(out, "match_me\n") == 0);

    char *wc_argv[] = {"wc", "-l", f2, NULL};
    assert(run_util("./build/wc", wc_argv, out, sizeof(out)) == 0);
    assert(strstr(out, "4") != NULL);

    char *du_argv[] = {"du", "-s", tmpdir, NULL};
    assert(run_util("./build/du", du_argv, out, sizeof(out)) == 0);
    assert(out[0] != '\0');

    char *mv_argv[] = {"mv", f2, f3, NULL};
    assert(run_util("./build/mv", mv_argv, NULL, 0) == 0);
    assert(stat(f2, &st) < 0 && stat(f3, &st) == 0);

    char *rm_argv[] = {"rm", "-rf", tmpdir, NULL};
    assert(run_util("./build/rm", rm_argv, NULL, 0) == 0);
    assert(stat(tmpdir, &st) < 0);

    /* Remove several directories in one call. */
    assert(mkdir(tmpdir, 0755) == 0);
    snprintf(sub, sizeof(sub), "%s/x/y", tmpdir);
    char *mk2_argv[] = {"mkdir", "-p", sub, NULL};
    assert(run_util("./build/mkdir", mk2_argv, NULL, 0) == 0);
    char one_sub[512];
    snprintf(one_sub, sizeof(one_sub), "%s/x", tmpdir);
    char *rm_y[] = {"rmdir", sub, one_sub, tmpdir, NULL};
    assert(run_util("./build/rmdir", rm_y, NULL, 0) == 0);

    /* A relative tree keeps rmdir -p from walking up into /tmp. */
    char tree[] = "brisa_rmdir_XXXXXX";
    assert(mkdtemp(tree) != NULL);
    snprintf(sub, sizeof(sub), "%s/x/y", tree);
    assert(run_util("./build/mkdir", mk2_argv, NULL, 0) == 0);
    snprintf(sub, sizeof(sub), "%s//x///y/", tree);
    char *rmd_argv[] = {"rmdir", "-p", sub, NULL};
    assert(run_util("./build/rmdir", rmd_argv, NULL, 0) == 0);
    assert(stat(tree, &st) < 0);
}

static void test_sys_and_proc_utils(void) {
    char out[4096];

    char *echo_argv[] = {"echo", "-n", "hi", "there", NULL};
    assert(run_util("./build/echo", echo_argv, out, sizeof(out)) == 0);
    assert(strcmp(out, "hi there") == 0);

    char *uname_argv[] = {"uname", "-s", "-m", NULL};
    assert(run_util("./build/uname", uname_argv, out, sizeof(out)) == 0);
    assert(strstr(out, "Linux") != NULL);

    char *date_argv[] = {"date", "-u", "+%Y", NULL};
    assert(run_util("./build/date", date_argv, out, sizeof(out)) == 0);
    assert(strlen(out) >= 4);

    char *free_argv[] = {"free", "-k", NULL};
    assert(run_util("./build/free", free_argv, out, sizeof(out)) == 0);
    assert(strstr(out, "Mem:") != NULL);

    char *uptime_argv[] = {"uptime", NULL};
    assert(run_util("./build/uptime", uptime_argv, out, sizeof(out)) == 0);
    assert(strstr(out, "up ") != NULL);

    char *df_argv[] = {"df", "/tmp", NULL};
    assert(run_util("./build/df", df_argv, out, sizeof(out)) == 0);
    assert(strstr(out, "Filesystem") != NULL);

    char *ps_argv[] = {"ps", NULL};
    assert(run_util("./build/ps", ps_argv, out, sizeof(out)) == 0);
    assert(strstr(out, "PID") != NULL);

    char *clear_argv[] = {"clear", NULL};
    assert(run_util("./build/clear", clear_argv, out, sizeof(out)) == 0);
    assert(strcmp(out, "\033[2J\033[H") == 0);

    char *sleep_argv[] = {"sleep", "0.01", NULL};
    assert(run_util("./build/sleep", sleep_argv, NULL, 0) == 0);

    /* Test kill utility against a spawned child */
    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        pause();
        _exit(0);
    }
    char pid_str[32];
    snprintf(pid_str, sizeof(pid_str), "%d", (int)child);
    char *kill_argv[] = {"kill", "-TERM", pid_str, NULL};
    assert(run_util("./build/kill", kill_argv, NULL, 0) == 0);
    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM);
}

/* Writes text to dir/name. */
static void write_text(const char *dir, const char *name, const char *text) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "w");
    assert(f != NULL);
    fputs(text, f);
    fclose(f);
}

static void test_modprobe_resolution(void) {
    char dir[] = "/tmp/brisa_mods_XXXXXX";
    assert(mkdtemp(dir) != NULL);
    write_text(dir, "modules.dep",
               "kernel/a/foo-bar.ko.xz: kernel/b/dep1.ko.xz\n"
               "kernel/b/dep1.ko.xz: kernel/c/dep2.ko\n"
               "kernel/c/dep2.ko:\n"
               "kernel/d/other.ko.xz:\n");
    write_text(dir, "modules.alias",
               "# Aliases extracted from modules themselves.\n"
               "alias usb:v1234p*d*ic08* foo_bar\n"
               "alias usb:v*p*d*ic08* other\n"
               "alias pci:v00008086d* other\n");
    write_text(dir, "modules.builtin", "kernel/drivers/x/builtin-mod.ko\n");

    char out[4096], expected[2048];
    snprintf(expected, sizeof(expected),
             "insmod %s/kernel/c/dep2.ko\ninsmod %s/kernel/b/dep1.ko.xz\n"
             "insmod %s/kernel/a/foo-bar.ko.xz\n",
             dir, dir, dir);

    /* By name ('-' and '_' are equivalent): dependencies first, deepest first. */
    char *by_name[] = {"modprobe", "-n", "-d", dir, "foo_bar", NULL};
    assert(run_util("./build/modprobe", by_name, out, sizeof(out)) == 0);
    assert(strcmp(out, expected) == 0);

    /* By alias: every matching module is loaded. */
    char *by_alias[] = {"modprobe", "-n", "-d", dir, "usb:v1234p0001d0100ic08isc06", NULL};
    assert(run_util("./build/modprobe", by_alias, out, sizeof(out)) == 0);
    assert(strncmp(out, expected, strlen(expected)) == 0);
    assert(strstr(out, "kernel/d/other.ko.xz") != NULL);

    /* Built-in modules succeed without loading anything. */
    char *builtin[] = {"modprobe", "-n", "-d", dir, "builtin_mod", NULL};
    assert(run_util("./build/modprobe", builtin, out, sizeof(out)) == 0);
    assert(out[0] == '\0');

    /* Unknown names fail; -q keeps stderr quiet. */
    char *missing[] = {"modprobe", "-q", "-n", "-d", dir, "pci:v0000ABCDd0001", NULL};
    assert(run_util("./build/modprobe", missing, out, sizeof(out)) == 1);
    assert(out[0] == '\0');

    char *rm_argv[] = {"rm", "-rf", dir, NULL};
    assert(run_util("./build/rm", rm_argv, NULL, 0) == 0);
}

/* Counts newline-terminated lines in s. */
static int count_lines(const char *s) {
    int n = 0;
    for (; *s != '\0'; s++) {
        n += *s == '\n';
    }
    return n;
}

static void test_loadkeys_maps(void) {
    char out[8192];

    char *us[] = {"loadkeys", "-t", "share/keymaps/us.map", NULL};
    assert(run_util("./build/loadkeys", us, out, sizeof(out)) == 0);
    assert(count_lines(out) == 48);
    assert(strstr(out, "\n12 - _ \\\n") != NULL);
    assert(strstr(out, "\n39 ; : none\n") != NULL);

    char *es[] = {"loadkeys", "-t", "share/keymaps/es.map", NULL};
    assert(run_util("./build/loadkeys", es, out, sizeof(out)) == 0);
    assert(count_lines(out) == 48);
    assert(strstr(out, "\n39 ñ Ñ none\n") != NULL);
    assert(strstr(out, "\n18 e E €\n") != NULL);
    assert(strstr(out, "\n40 dead_acute dead_diaeresis {\n") != NULL);
    assert(strstr(out, "\n26 dead_grave dead_circumflex [\n") != NULL);
    assert(strstr(out, "\n53 - _ none\n") != NULL);

    char *latam[] = {"loadkeys", "-t", "share/keymaps/latam.map", NULL};
    assert(run_util("./build/loadkeys", latam, out, sizeof(out)) == 0);
    assert(count_lines(out) == 48);
    assert(strstr(out, "\n16 q Q @\n") != NULL);
    assert(strncmp(out, "41 | ° ¬\n", strlen("41 | ° ¬\n")) == 0);
    assert(strstr(out, "\n43 } ] dead_grave\n") != NULL);

    char bad[] = "/tmp/brisa_keymap_XXXXXX";
    int fd = mkstemp(bad);
    assert(fd >= 0);
    const char *bad_lines = "39 ñ Ñ\n"; /* missing the AltGr column */
    assert(write(fd, bad_lines, strlen(bad_lines)) == (ssize_t)strlen(bad_lines));
    close(fd);
    char *invalid[] = {"loadkeys", "-t", bad, NULL};
    assert(run_util("./build/loadkeys", invalid, out, sizeof(out)) == 1);
    unlink(bad);
}

static void test_ip_netlink(void) {
    char out[4096];

    char *link_lo[] = {"ip", "link", "show", "lo", NULL};
    assert(run_util("./build/ip", link_lo, out, sizeof(out)) == 0);
    assert(strstr(out, "lo:") != NULL && strstr(out, "LOOPBACK") != NULL);

    char *addr_lo[] = {"ip", "addr", "show", "lo", NULL};
    assert(run_util("./build/ip", addr_lo, out, sizeof(out)) == 0);
    assert(strstr(out, "127.0.0.1/8") != NULL);

    char *route_show[] = {"ip", "route", "show", NULL};
    assert(run_util("./build/ip", route_show, out, sizeof(out)) == 0);

    char *bad_cidr[] = {"ip", "addr", "add", "999.999.0.1/24", "dev", "lo", NULL};
    assert(run_util("./build/ip", bad_cidr, out, sizeof(out)) == 1);

    char *missing_if[] = {"ip", "link", "set", "no_such_if_xyz", "up", NULL};
    assert(run_util("./build/ip", missing_if, out, sizeof(out)) == 1);
}

int main(void) {
    RUN_TEST(test_loadkeys_maps);
    RUN_TEST(test_file_ops_utils);
    RUN_TEST(test_sys_and_proc_utils);
    RUN_TEST(test_modprobe_resolution);
    RUN_TEST(test_ip_netlink);

    printf("All %d utility unit tests passed.\n", tests_run);
    return 0;
}
