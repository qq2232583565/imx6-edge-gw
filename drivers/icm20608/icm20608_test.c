#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

struct icm20608_data {
	int16_t accel_x;
	int16_t accel_y;
	int16_t accel_z;
	int16_t temp;
	int16_t gyro_x;
	int16_t gyro_y;
	int16_t gyro_z;
};

static volatile sig_atomic_t g_stop = 0;

static void handle_sigint(int sig)
{
	(void)sig;
	g_stop = 1;
}

int main(void)
{
	const char *dev_path = "/dev/gw_icm20608";
	int fd;
	struct icm20608_data d;

	signal(SIGINT, handle_sigint);

	fd = open(dev_path, O_RDONLY);
	if (fd < 0) {
		perror("open /dev/gw_icm20608 failed");
		return 1;
	}

	printf("[icm20608_test] reading %s at 5Hz (tilt/shake board, Ctrl+C to exit)...\n",
	       dev_path);

	while (!g_stop) {
		ssize_t n = read(fd, &d, sizeof(d));
		if (n == (ssize_t)sizeof(d)) {
			/* 量程 ±16g -> 2048 LSB/g；±2000dps -> 16.4 LSB/(dps) */
			double ax = d.accel_x / 2048.0;
			double ay = d.accel_y / 2048.0;
			double az = d.accel_z / 2048.0;
			double gx = d.gyro_x  / 16.4;
			double gy = d.gyro_y  / 16.4;
			double gz = d.gyro_z  / 16.4;
			double temp_c = (d.temp - 25.0) / 326.8 + 25.0;

			printf("Acc(g): X=%+6.2f Y=%+6.2f Z=%+6.2f | Gyro(dps): X=%+7.1f Y=%+7.1f Z=%+7.1f | T=%5.1fC\n",
			       ax, ay, az, gx, gy, gz, temp_c);
			fflush(stdout);
		} else {
			perror("read failed");
			break;
		}
		usleep(200000);
	}

	close(fd);
	printf("\n[icm20608_test] exited cleanly\n");
	return 0;
}