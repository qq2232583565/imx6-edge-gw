#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;

static void handle_sigint(int sig)
{
	(void)sig;
	g_stop = 1;
}

int main(int argc, char *argv[])
{
	int fd;
	char name[128] = "unknown";
	struct pollfd pfd;
	int press_cnt = 0;

	if (argc != 2) {
		fprintf(stderr, "Usage: %s /dev/input/eventX\n", argv[0]);
		return 1;
	}

	signal(SIGINT, handle_sigint);

	fd = open(argv[1], O_RDONLY);
	if (fd < 0) {
		perror("open input device failed");
		return 1;
	}

	if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) >= 0) {
		printf("[key_test] opened %s (name=\"%s\")\n", argv[1], name);
	}
	printf("[key_test] waiting for KEY0 events via poll()... (Ctrl+C to exit)\n");

	pfd.fd = fd;
	pfd.events = POLLIN;

	while (!g_stop) {
		int ret = poll(&pfd, 1, 5000);
		if (ret < 0) {
			if (errno == EINTR)
				continue;
			perror("poll failed");
			break;
		}
		if (ret == 0) {
			/* 5 秒无按键超时，证明进程处于阻塞休眠态，不空转占 CPU */
			continue;
		}
		if (pfd.revents & POLLIN) {
			struct input_event ev;
			ssize_t n = read(fd, &ev, sizeof(ev));
			if (n == (ssize_t)sizeof(ev) && ev.type == EV_KEY) {
				if (ev.value == 1)
					press_cnt++;
				printf("[key_test] code=%u value=%d (%s) total_press=%d\n",
				       ev.code, ev.value,
				       ev.value ? "PRESSED" : "RELEASED",
				       press_cnt);
				fflush(stdout);
			}
		}
	}

	close(fd);
	printf("\n[key_test] exited cleanly (total_press=%d)\n", press_cnt);
	return 0;
}