#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

struct ap3216c_data {
	uint16_t ir;
	uint16_t als;
	uint16_t ps;
};

static volatile sig_atomic_t g_stop = 0;

static void handle_sigint(int sig)
{
	(void)sig;
	g_stop = 1;
}

int main(void)
{
	const char *dev_path = "/dev/gw_ap3216c";
	int fd;
	struct ap3216c_data data;

	signal(SIGINT, handle_sigint);

	fd = open(dev_path, O_RDONLY);
	if (fd < 0) {
		perror("open /dev/gw_ap3216c failed");
		return 1;
	}

	printf("[ap3216c_test] reading %s at 5Hz (cover sensor or shine light, Ctrl+C to exit)...\n",
	       dev_path);

	while (!g_stop) {
		ssize_t n = read(fd, &data, sizeof(data));
		if (n == (ssize_t)sizeof(data)) {
			printf("IR=%-5u  ALS(light)=%-5u  PS(proximity)=%-5u\n",
			       data.ir, data.als, data.ps);
			fflush(stdout);
		} else {
			perror("read failed");
			break;
		}
		usleep(200000); /* 200ms = 5Hz */
	}

	close(fd);
	printf("\n[ap3216c_test] exited cleanly\n");
	return 0;
}