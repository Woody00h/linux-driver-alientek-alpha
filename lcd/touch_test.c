// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	struct input_event event;
	struct input_absinfo axis;
	char name[256] = {0};
	int fd;

	if (argc != 2) {
		fprintf(stderr, "Usage: %s /dev/input/eventN\n", argv[0]);
		return EXIT_FAILURE;
	}
	fd = open(argv[1], O_RDONLY);
	if (fd < 0) {
		perror(argv[1]);
		return EXIT_FAILURE;
	}
	if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) < 0 ||
	    ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &axis) < 0) {
		fprintf(stderr, "Cannot read multitouch device information\n");
		close(fd);
		return EXIT_FAILURE;
	}
	printf("%s: %s, X=%d..%d\n", argv[1], name, axis.minimum, axis.maximum);
	if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &axis) < 0) {
		perror("ABS_MT_POSITION_Y");
		close(fd);
		return EXIT_FAILURE;
	}
	printf("Y=%d..%d; Ctrl+C to stop. No drawing or input grab.\n",
	       axis.minimum, axis.maximum);
	setvbuf(stdout, NULL, _IOLBF, 0);
	for (;;) {
		size_t done = 0;
		while (done < sizeof(event)) {
			ssize_t n = read(fd, (char *)&event + done, sizeof(event) - done);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0) {
				if (n < 0) perror("read");
				close(fd);
				return n < 0 ? EXIT_FAILURE : EXIT_SUCCESS;
			}
			done += (size_t)n;
		}
		if (event.type == EV_SYN && event.code == SYN_DROPPED) {
			puts("WARNING: events lost; restart test for a complete stream");
		} else if (event.type == EV_SYN && event.code == SYN_REPORT) {
			puts("--- frame ---");
		} else if (event.type == EV_ABS || event.type == EV_KEY) {
			printf("type=%u code=%u value=%d\n", event.type, event.code, event.value);
		}
	}
}
