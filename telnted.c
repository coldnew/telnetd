/* telnted.c - Standalone telnet server daemon for Linux
 *
 * Based on toybox telnetd by Sandeep Sharma <sandeep.jack2756@gmail.com>
 * and Kyungwan Han <asura321@gmail.com>
 *
 * Licensed under BSD-2-Clause (toybox license)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <sys/utsname.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <fcntl.h>
#include <termios.h>
#include <pty.h>
#include <arpa/telnet.h>
#include <syslog.h>

#define BUFSIZE 4096

struct term_session {
  int new_fd, pty_fd;
  pid_t child_pid;
  int buff1_avail, buff2_avail;
  int buff1_written, buff2_written;
  int rem;
  unsigned char buff1[BUFSIZE], buff2[BUFSIZE];
  struct term_session *next;
};

struct telnted_config {
  char *login_path;
  char *issue_path;
  int port;
  char *host_addr;
  long w_sec;
  int flag_F;
  int flag_i;
  int flag_S;
  int flag_K;
  int flag_b;
  int flag_l;
  int flag_f;
  int flag_p;
  int flag_w;
} config;

static struct term_session *session_list;
static volatile sig_atomic_t got_signal;
static pid_t fork_pid;
static unsigned char toybuf[4096];

static void die(const char *msg)
{
  perror(msg);
  exit(1);
}

static void die_printf(const char *fmt, const char *arg)
{
  fprintf(stderr, fmt, arg);
  putc('\n', stderr);
  exit(1);
}

static ssize_t readall(int fd, void *buf, size_t len)
{
  size_t count = 0;
  while (count < len) {
    int i = read(fd, (char *)buf + count, len - count);
    if (!i) break;
    if (i < 0) return i;
    count += i;
  }
  return count;
}

static ssize_t writeall(int fd, const void *buf, size_t len)
{
  size_t count = 0;
  while (count < len) {
    int i = write(fd, (const char *)buf + count, len - count);
    if (i < 1) return i;
    count += i;
  }
  return count;
}

static void *xzalloc(size_t size)
{
  void *ret = calloc(1, size);
  if (!ret) die("calloc");
  return ret;
}

static int xsocket(int domain, int type, int protocol)
{
  int fd = socket(domain, type, protocol);
  if (fd < 0) die("socket");
  fcntl(fd, F_SETFD, FD_CLOEXEC);
  return fd;
}

static void xsetsockopt(int fd, int level, int opt, void *val, socklen_t len)
{
  if (setsockopt(fd, level, opt, val, len) < 0) die("setsockopt");
}

static void xbind(int fd, const struct sockaddr *sa, socklen_t len)
{
  if (bind(fd, sa, len) < 0) die("bind");
}

static void xclose(int fd)
{
  if (fd >= 0) close(fd);
}

static void sig_handler(int sig)
{
  got_signal = sig;
}

static void get_sockaddr(char *host, void *buf)
{
  in_port_t port_num = htons(config.port);
  struct addrinfo hints, *result;
  int status, af = AF_UNSPEC;
  char *s;

  if (*host == '[') {
    host++;
    s = strchr(host, ']');
    if (s) *s++ = 0;
    else die_printf("bad address '%s'", host - 1);
    af = AF_INET6;
  } else {
    s = strrchr(host, ':');
    if (s && strchr(host, ':') == s) {
      *s = 0;
      af = AF_INET;
    } else if (s && strchr(host, ':') != s) {
      af = AF_INET6;
      s = 0;
    }
  }

  if (s && *s) {
    char *ss;
    unsigned long p = strtoul(s, &ss, 0);
    if (!*s || *ss || p > 65535) die_printf("bad port '%s'", s);
    port_num = htons(p);
  }

  memset(&hints, 0, sizeof(struct addrinfo));
  hints.ai_family = af;
  hints.ai_socktype = SOCK_STREAM;

  status = getaddrinfo(host, NULL, &hints, &result);
  if (status) die_printf("bad address: %s", gai_strerror(status));

  memcpy(buf, result->ai_addr, result->ai_addrlen);
  freeaddrinfo(result);

  if (af == AF_INET)
    ((struct sockaddr_in *)buf)->sin_port = port_num;
  else
    ((struct sockaddr_in6 *)buf)->sin6_port = port_num;
}

static int listen_socket(void)
{
  int s, af = AF_INET, yes = 1;
  struct sockaddr_storage buf;

  memset(&buf, 0, sizeof(buf));
  if (config.flag_b) {
    get_sockaddr(config.host_addr, &buf);
    af = ((struct sockaddr *)&buf)->sa_family;
  } else {
    ((struct sockaddr_in *)&buf)->sin_port = htons(config.port);
    ((struct sockaddr_in *)&buf)->sin_family = af;
  }
  s = xsocket(af, SOCK_STREAM, 0);
  xsetsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
  xbind(s, (struct sockaddr *)&buf,
        (af == AF_INET) ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6));

  if (listen(s, 1) < 0) die("listen");
  return s;
}

static void write_issue(char *tty)
{
  int size;
  unsigned char ch = 0;
  struct utsname u;
  int fd = open(config.issue_path, O_RDONLY);

  if (fd < 0) return;
  uname(&u);
  while ((size = readall(fd, &ch, 1)) > 0) {
    if (ch == '\\' || ch == '%') {
      if (readall(fd, &ch, 1) <= 0) die("read issue");
      if (ch == 's') fputs(u.sysname, stdout);
      if (ch == 'n' || ch == 'h') fputs(u.nodename, stdout);
      if (ch == 'r') fputs(u.release, stdout);
      if (ch == 'm') fputs(u.machine, stdout);
      if (ch == 'l') fputs(tty, stdout);
    } else if (ch == '\n') {
      fputs("\n\r", stdout);
    } else fputc(ch, stdout);
  }
  fflush(NULL);
  close(fd);
}

static int new_session(int sockfd)
{
  char *argv_login[] = {NULL, "-h", NULL, NULL};
  char tty_name[30];
  int fd, i = 1;
  unsigned char intial_iacs[] = {IAC, DO, TELOPT_ECHO, IAC, DO, TELOPT_NAWS,
    IAC, WILL, TELOPT_ECHO, IAC, WILL, TELOPT_SGA};
  struct sockaddr_storage sa;
  socklen_t sl = sizeof(sa);

  setsockopt(sockfd, SOL_SOCKET, SO_KEEPALIVE, &i, sizeof(i));

  writeall(config.flag_i ? 1 : sockfd, intial_iacs, sizeof(intial_iacs));

  fork_pid = forkpty(&fd, tty_name, NULL, NULL);
  if (fork_pid > 0) return fd;
  if (fork_pid < 0) die("forkpty");

  if (getpeername(sockfd, (void *)&sa, &sl)) die("getpeername");
  if (getnameinfo((void *)&sa, sl, (char *)toybuf, sizeof(toybuf), NULL, 0, NI_NUMERICHOST))
    die("getnameinfo");

  write_issue(tty_name);
  argv_login[0] = config.login_path;
  argv_login[2] = (char *)toybuf;
  execvp(argv_login[0], argv_login);
  exit(EXIT_FAILURE);
}

static void handle_iacs(struct term_session *tm, int c, int fd)
{
  unsigned char *curr, *start, *end;
  int i = 0;

  curr = start = tm->buff2 + tm->buff2_avail;
  end = tm->buff2 + c - 1;
  tm->rem = 0;
  while (curr <= end) {
    if (*curr != IAC) {
      if (*curr != '\r') {
        toybuf[i++] = *curr++;
        continue;
      } else {
        toybuf[i++] = *curr;
        curr += 2;
        if (curr < end && (*curr == '\n' || *curr == '\0'))
          curr++;
        continue;
      }
    }

    if ((curr + 1) > end) {
      tm->rem = 1;
      break;
    }
    if (*(curr + 1) == IAC) {
      toybuf[i++] = *(curr + 1);
      curr += 2;
      continue;
    }
    if (*(curr + 1) == NOP || *(curr + 1) == SE) {
      curr += 2;
      continue;
    }

    if (*(curr + 1) == SB) {
      if (*(curr + 2) == TELOPT_NAWS) {
        struct winsize ws;
        if ((curr + 8) >= end) {
          tm->rem = end - curr;
          break;
        }
        ws.ws_col = (curr[3] << 8) | curr[4];
        ws.ws_row = (curr[5] << 8) | curr[6];
        ioctl(fd, TIOCSWINSZ, (char *)&ws);
        curr += 9;
        continue;
      } else {
        curr++, tm->rem++;
        while (*curr != IAC && curr <= end) {
          curr++;
          tm->rem++;
        }
        if (*curr == IAC) {
          tm->rem = 0;
          continue;
        } else break;
      }
    }
    curr += 3;
  }
  memcpy(start, toybuf, i);
  memcpy(start + i, end - tm->rem, tm->rem);
  tm->buff2_avail += i;
}

static int dup_iacs(unsigned char *start, int fd, int len)
{
  unsigned char arr[] = {IAC, IAC};
  unsigned char *needle;
  int ret = 0, c;

  while (len) {
    if (*start == IAC) {
      if (writeall(fd, arr, sizeof(arr)) != 2) break;
      start++;
      ret++;
      len--;
      continue;
    }
    needle = memchr(start, IAC, len);
    if (needle) c = needle - start;
    else c = len;
    if (writeall(fd, start, c) < 0) break;
    len -= c;
    ret += c;
    start += c;
  }
  return ret;
}

static void usage(void)
{
  fprintf(stderr,
    "Usage: telnted [-F|-i] [-w SEC] [-p PORT] [-b ADDR[:PORT]]\n"
    "              [-l LOGIN] [-f ISSUE_FILE] [-K] [-S]\n"
    "\n"
    "Handle incoming telnet connections\n"
    "\n"
    "  -l LOGIN      Exec LOGIN on connect\n"
    "  -f ISSUE_FILE Display ISSUE_FILE instead of /etc/issue\n"
    "  -K            Close connection as soon as login exits\n"
    "  -p PORT       Port to listen on\n"
    "  -b ADDR[:PORT] Address to bind to\n"
    "  -F            Run in foreground\n"
    "  -i            Inetd mode\n"
    "  -w SEC        Inetd 'wait' mode, linger time SEC\n"
    "  -S            Log to syslog (implied by -i or without -F and -w)\n");
  exit(1);
}

int main(int argc, char *argv[])
{
  fd_set rd, wr;
  struct term_session *tm = NULL;
  struct timeval tv, *tv_ptr = NULL;
  int pty_fd, new_fd, c = 0, w, master_fd = 0;
  int gmax_fd = 0;
  int opt;

  memset(&config, 0, sizeof(config));
  config.port = 23;
  config.login_path = "/bin/login";
  config.issue_path = "/etc/issue.net";

  while ((opt = getopt(argc, argv, "l:f:p:b:w:FKiS")) != -1) {
    switch (opt) {
      case 'l': config.login_path = optarg; config.flag_l = 1; break;
      case 'f': config.issue_path = optarg; config.flag_f = 1; break;
      case 'p': config.port = atoi(optarg); config.flag_p = 1; break;
      case 'b': config.host_addr = optarg; config.flag_b = 1; break;
      case 'w': config.w_sec = atol(optarg); config.flag_w = 1; break;
      case 'F': config.flag_F = 1; break;
      case 'i': config.flag_i = 1; break;
      case 'K': config.flag_K = 1; break;
      case 'S': config.flag_S = 1; break;
      default: usage();
    }
  }

  if (config.flag_w && config.flag_i) {
    fprintf(stderr, "Error: -w and -i are mutually exclusive\n");
    exit(1);
  }

  if (config.flag_w) config.flag_F = 1;

  signal(SIGCHLD, sig_handler);

  if (!config.flag_i) {
    master_fd = listen_socket();
    fcntl(master_fd, F_SETFD, FD_CLOEXEC);
    if (master_fd > gmax_fd) gmax_fd = master_fd;
    if (!config.flag_F) daemon(0, 0);
  } else {
    pty_fd = new_session(0);
    if (pty_fd > gmax_fd) gmax_fd = pty_fd;
    tm = xzalloc(sizeof(struct term_session));
    tm->child_pid = fork_pid;
    tm->new_fd = 0;
    tm->pty_fd = pty_fd;
    tm->next = session_list;
    session_list = tm;
  }

  if (config.flag_w && !session_list) {
    tv.tv_sec = config.w_sec;
    tv.tv_usec = 0;
    tv_ptr = &tv;
  }

  for (;;) {
    FD_ZERO(&rd);
    FD_ZERO(&wr);
    if (!config.flag_i) FD_SET(master_fd, &rd);

    tm = session_list;
    while (tm) {
      if (tm->pty_fd > 0 && tm->buff1_avail < BUFSIZE)
        FD_SET(tm->pty_fd, &rd);
      if (tm->new_fd >= 0 && tm->buff2_avail < BUFSIZE)
        FD_SET(tm->new_fd, &rd);
      if (tm->pty_fd > 0 && (tm->buff2_avail - tm->buff2_written) > 0)
        FD_SET(tm->pty_fd, &wr);
      if (tm->new_fd >= 0 && (tm->buff1_avail - tm->buff1_written) > 0)
        FD_SET(tm->new_fd, &wr);
      tm = tm->next;
    }

    int r = select(gmax_fd + 1, &rd, &wr, NULL, tv_ptr);
    if (!r) {
      fprintf(stderr, "select timed out\n");
      exit(1);
    }
    if (r < 0) {
      if (errno == EINTR) continue;
      die("select");
    }

    if (!config.flag_i && FD_ISSET(master_fd, &rd)) {
      new_fd = accept(master_fd, NULL, NULL);
      if (new_fd < 0) continue;
      tv_ptr = NULL;
      fcntl(new_fd, F_SETFD, FD_CLOEXEC);
      if (new_fd > gmax_fd) gmax_fd = new_fd;
      pty_fd = new_session(new_fd);
      if (pty_fd > gmax_fd) gmax_fd = pty_fd;

      tm = xzalloc(sizeof(struct term_session));
      tm->child_pid = fork_pid;
      tm->new_fd = new_fd;
      tm->pty_fd = pty_fd;
      tm->next = session_list;
      session_list = tm;
    }

    tm = session_list;
    for (; tm; tm = tm->next) {
      if (FD_ISSET(tm->pty_fd, &rd)) {
        c = read(tm->pty_fd,
                 tm->buff1 + tm->buff1_avail,
                 BUFSIZE - tm->buff1_avail);
        if (c <= 0) break;
        tm->buff1_avail += c;
        w = dup_iacs(tm->buff1 + tm->buff1_written,
                     tm->new_fd + config.flag_i,
                     tm->buff1_avail - tm->buff1_written);
        if (w < 0) break;
        tm->buff1_written += w;
      }
      if (FD_ISSET(tm->new_fd, &rd)) {
        c = read(tm->new_fd,
                 tm->buff2 + tm->buff2_avail,
                 BUFSIZE - tm->buff2_avail);
        if (c <= 0) {
          xclose(tm->new_fd);
          tm->new_fd = -1;
          xclose(tm->pty_fd);
          tm->pty_fd = -1;
          break;
        }
        handle_iacs(tm, c, tm->pty_fd);
        w = write(tm->pty_fd,
                  tm->buff2 + tm->buff2_written,
                  tm->buff2_avail - tm->buff2_written);
        if (w < 0) break;
        tm->buff2_written += w;
      }
      if (FD_ISSET(tm->pty_fd, &wr)) {
        w = write(tm->pty_fd,
                  tm->buff2 + tm->buff2_written,
                  tm->buff2_avail - tm->buff2_written);
        if (w < 0) break;
        tm->buff2_written += w;
      }
      if (FD_ISSET(tm->new_fd, &wr)) {
        w = dup_iacs(tm->buff1 + tm->buff1_written,
                     tm->new_fd + config.flag_i,
                     tm->buff1_avail - tm->buff1_written);
        if (w < 0) break;
        tm->buff1_written += w;
      }
      if (tm->buff1_written == tm->buff1_avail)
        tm->buff1_written = tm->buff1_avail = 0;
      if (tm->buff2_written == tm->buff2_avail)
        tm->buff2_written = tm->buff2_avail = 0;
      fflush(NULL);
    }

    if (got_signal) {
      int status;
      struct term_session *prev = NULL;
      pid_t pid;

      got_signal = 0;
      while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        got_signal++;

        for (tm = session_list; tm; tm = tm->next) {
          if (tm->child_pid == pid) break;
          prev = tm;
        }
        if (!tm) {
          fprintf(stderr, "unexpected child %d\n", pid);
          continue;
        }

        if (config.flag_i) exit(EXIT_SUCCESS);

        if (!prev) session_list = session_list->next;
        else prev->next = tm->next;
        xclose(tm->pty_fd);
        xclose(tm->new_fd);
        free(tm);
      }
    }
  }
}
