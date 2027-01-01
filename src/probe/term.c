#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include "term.h"

static struct termios orig_termios;
static int raw_active = 0;
static int atexit_registered = 0;
static volatile sig_atomic_t sigwinch_flag = 0;
static volatile sig_atomic_t sigstop_flag = 0;
static volatile sig_atomic_t sigtstp_flag = 0;
static volatile sig_atomic_t sigcont_flag = 0;

static void write_literal(const char *s) {
    size_t len = strlen(s);
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(STDOUT_FILENO, s + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        off += (size_t)n;
    }
}

static void on_sigwinch(int sig) {
    (void)sig;
    sigwinch_flag = 1;
}

static void on_sigterm(int sig) {
    (void)sig;
    sigstop_flag = 1;
}

static void on_sigtstp(int sig) {
    (void)sig;
    sigtstp_flag = 1;
}

static void on_sigcont(int sig) {
    (void)sig;
    sigcont_flag = 1;
}

static void install_signal(int sig, void (*handler)(int)) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handler;
    sigaction(sig, &sa, NULL);
}

static int term_apply_raw(void) {
    struct termios raw = orig_termios;
    raw.c_iflag &= (tcflag_t)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= (tcflag_t)~(OPOST);
    raw.c_cflag |= (tcflag_t)(CS8);
    raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;

    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) return 0;
    raw_active = 1;
    write_literal("\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H");
    return 1;
}

void term_leave_raw(void) {
    if (!raw_active) return;
    raw_active = 0;
    write_literal("\x1b[0m\x1b[?25h\x1b[?1049l");
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_termios);
}

int64_t term_is_tty(void) {
    return (isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)) ? 1 : 0;
}

int64_t term_enter_raw(void) {
    if (!term_is_tty()) return 0;
    if (tcgetattr(STDIN_FILENO, &orig_termios) != 0) return 0;
    if (!term_apply_raw()) return 0;
    if (!atexit_registered) {
        atexit(term_leave_raw);
        atexit_registered = 1;
    }

    install_signal(SIGWINCH, on_sigwinch);
    install_signal(SIGTERM, on_sigterm);
    install_signal(SIGINT, on_sigterm);
    install_signal(SIGHUP, on_sigterm);
    install_signal(SIGTSTP, on_sigtstp);
    install_signal(SIGCONT, on_sigcont);
    return 1;
}

int64_t term_check_suspend(void) {
    if (sigtstp_flag) {
        sigtstp_flag = 0;
        term_leave_raw();
        install_signal(SIGTSTP, SIG_DFL);
        raise(SIGTSTP);
        sigcont_flag = 0;
        install_signal(SIGTSTP, on_sigtstp);
        term_apply_raw();
        return 1;
    }
    if (sigcont_flag) {
        sigcont_flag = 0;
        if (!raw_active) term_apply_raw();
        return 1;
    }
    return 0;
}

void term_get_size(int64_t *cols, int64_t *rows) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *cols = (int64_t)ws.ws_col;
        *rows = (int64_t)ws.ws_row;
    } else {
        *cols = 80;
        *rows = 24;
    }
}

int64_t term_resized(void) {
    if (sigwinch_flag) {
        sigwinch_flag = 0;
        return 1;
    }
    return 0;
}

int64_t term_interrupted(void) {
    return sigstop_flag ? 1 : 0;
}

static int is_incomplete_esc(const unsigned char *buf, size_t len) {
    if (len == 0 || buf[0] != 0x1b) return 0;
    if (len == 1) return 1;
    if (buf[1] == '[') {
        for (size_t i = 2; i < len; i++) {
            if (buf[i] >= 0x40 && buf[i] <= 0x7e) return 0;
        }
        return 1;
    }
    if (buf[1] == 'O') return len < 3;
    if (buf[1] == ']') {
        for (size_t i = 2; i < len; i++) {
            if (buf[i] == 0x07) return 0;
            if (buf[i] == 0x1b && i + 1 < len && buf[i + 1] == '\\') return 0;
        }
        return 1;
    }
    return 0;
}

int64_t term_dequeue_key(const unsigned char *queue, size_t *pos, size_t len) {
    while (*pos < len) {
        unsigned char ch = queue[(*pos)++];
        if (ch == 0x1b && *pos < len) {
            unsigned char next = queue[(*pos)++];
            if (next == '[') {
                while (*pos < len) {
                    unsigned char b = queue[(*pos)++];
                    if (b >= 0x40 && b <= 0x7e) break;
                }
            } else if (next == 'O') {
                if (*pos < len) (*pos)++;
            } else if (next == ']') {
                while (*pos < len) {
                    unsigned char b = queue[(*pos)++];
                    if (b == 0x07) break;
                    if (b == 0x1b && *pos < len && queue[*pos] == '\\') {
                        (*pos)++;
                        break;
                    }
                }
            }
            continue;
        }
        return (int64_t)ch;
    }
    return -1;
}

int64_t term_poll_key(int64_t timeout_ms) {
    /* Buffered input: one read drains a burst (escape sequences, paste)
     * instead of a poll+read syscall pair per byte. */
    static unsigned char queue[64];
    static size_t queue_pos = 0, queue_len = 0;
    if (queue_pos < queue_len) {
        int64_t k = term_dequeue_key(queue, &queue_pos, queue_len);
        if (k >= 0) return k;
    }
    struct pollfd pfd;
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int timeout = timeout_ms < 0 ? -1 :
        (timeout_ms > INT_MAX ? INT_MAX : (int)timeout_ms);
    int rc = poll(&pfd, 1, timeout);
    if (rc <= 0) return -1;
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return -2;
    if (pfd.revents & POLLIN) {
        ssize_t n = read(STDIN_FILENO, queue, sizeof(queue));
        if (n > 0) {
            queue_len = (size_t)n;
            queue_pos = 0;
            /* Give split SSH/paste escape sequences a brief window to finish. */
            while (queue_len < sizeof(queue) && is_incomplete_esc(queue, queue_len)) {
                pfd.revents = 0;
                if (poll(&pfd, 1, 25) <= 0 || !(pfd.revents & POLLIN)) break;
                ssize_t more = read(STDIN_FILENO, queue + queue_len,
                                    sizeof(queue) - queue_len);
                if (more <= 0) break;
                queue_len += (size_t)more;
            }
            return term_dequeue_key(queue, &queue_pos, queue_len);
        }
        if (n == 0) return -2;
    }
    return -1;
}

void term_write_all(const char *data, int64_t len) {
    if (!data || len <= 0) return;
    size_t off = 0;
    size_t total = (size_t)len;
    while (off < total) {
        ssize_t n = write(STDOUT_FILENO, data + off, total - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        off += (size_t)n;
    }
}
