// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#define SLOTS 32
struct point { int active, valid_x, valid_y, x, y, previous, px, py; };
struct canvas {
	int fd, w, h, bytes, x0, y0, x1, y1;
	struct fb_fix_screeninfo fix;
	struct fb_var_screeninfo var;
	unsigned char *data;
	uint32_t ink;
};
static volatile sig_atomic_t stop;
static void interrupted(int sig) { (void)sig; stop = 1; }
static int field_ok(struct fb_bitfield f, unsigned int bpp)
{
	return !f.msb_right && f.length <= 8 && f.offset <= bpp && f.length <= bpp - f.offset;
}
static uint32_t component(unsigned int v, struct fb_bitfield f)
{
	return f.length ? ((v * ((1U << f.length) - 1) + 127) / 255) << f.offset : 0;
}
static void dot(struct canvas *c, int x, int y)
{
	for (int dy = -3; dy <= 3; dy++)
		for (int dx = -3; dx <= 3; dx++) {
			int xx = x + dx, yy = y + dy;
			if (dx * dx + dy * dy > 9 || xx < 0 || yy < 0 || xx >= c->w || yy >= c->h)
				continue;
			size_t offset = ((size_t)yy * c->w + xx) * c->bytes;
			for (int b = 0; b < c->bytes; b++)
				c->data[offset + b] = c->ink >> (8 * b);
			if (xx < c->x0) c->x0 = xx;
			if (yy < c->y0) c->y0 = yy;
			if (xx > c->x1) c->x1 = xx;
			if (yy > c->y1) c->y1 = yy;
		}
}
static void line(struct canvas *c, int x, int y, int end_x, int end_y)
{
	int dx = abs(end_x - x), dy = -abs(end_y - y);
	int sx = x < end_x ? 1 : -1, sy = y < end_y ? 1 : -1, error = dx + dy;
	for (;;) {
		dot(c, x, y);
		if (x == end_x && y == end_y) break;
		int twice = 2 * error;
		if (twice >= dy) { error += dy; x += sx; }
		if (twice <= dx) { error += dx; y += sy; }
	}
}
static int flush(struct canvas *c)
{
	if (c->x1 < c->x0) return 0;
	for (int y = c->y0; y <= c->y1; y++) {
		size_t done = 0, length = (size_t)(c->x1 - c->x0 + 1) * c->bytes;
		unsigned char *p = c->data + ((size_t)y * c->w + c->x0) * c->bytes;
		off_t offset = (off_t)(y + c->var.yoffset) * c->fix.line_length +
			      (off_t)(c->x0 + c->var.xoffset) * c->bytes;
		while (done < length) {
			ssize_t n = pwrite(c->fd, p + done, length - done, offset + done);
			if (n < 0 && errno == EINTR) { if (stop) return -1; continue; }
			if (n <= 0) { if (!n) errno = EIO; perror("framebuffer write"); return -1; }
			done += (size_t)n;
		}
	}
	c->x0 = c->w; c->y0 = c->h; c->x1 = c->y1 = -1;
	return 0;
}
static int clear(struct canvas *c)
{
	memset(c->data, 0, (size_t)c->w * c->h * c->bytes);
	/* Set opaque alpha on formats that have an alpha channel. */
	uint32_t alpha = component(255, c->var.transp);
	for (size_t i = 0; i < (size_t)c->w * c->h; i++)
		for (int b = 0; b < c->bytes; b++) c->data[i * c->bytes + b] = alpha >> (8 * b);
	c->x0 = c->y0 = 0; c->x1 = c->w - 1; c->y1 = c->h - 1;
	return flush(c);
}
static int scale(int value, struct input_absinfo a, int pixels)
{
	if (value < a.minimum) value = a.minimum;
	if (value > a.maximum) value = a.maximum;
	return (int)(((int64_t)value - a.minimum) * (pixels - 1) / ((int64_t)a.maximum - a.minimum));
}
int main(int argc, char **argv)
{
	struct canvas c = {.fd = -1};
	struct point points[SLOTS] = {0};
	struct input_absinfo ax, ay, slots;
	struct termios saved, raw;
	struct sigaction action = {.sa_handler = interrupted};
	int input = -1, tty = -1, old_mode = KD_TEXT, mode_changed = 0, term_changed = 0;
	int result = EXIT_FAILURE, slot = 0, count, keyboard;
	const char *fb = argc > 2 ? argv[2] : "/dev/fb0";
	if (argc < 2 || argc > 3) {
		fprintf(stderr, "Usage: %s /dev/input/eventN [/dev/fb0]\n", argv[0]);
		return EXIT_FAILURE;
	}
	input = open(argv[1], O_RDONLY);
	if (input < 0) { perror(argv[1]); goto out; }
	if (ioctl(input, EVIOCGABS(ABS_MT_POSITION_X), &ax) < 0 ||
	    ioctl(input, EVIOCGABS(ABS_MT_POSITION_Y), &ay) < 0 ||
	    ioctl(input, EVIOCGABS(ABS_MT_SLOT), &slots) < 0) {
		fprintf(stderr, "Type-B multitouch device required\n"); goto out;
	}
	if (ax.maximum <= ax.minimum || ay.maximum <= ay.minimum || slots.minimum != 0 ||
	    slots.maximum < 0 || slots.maximum >= SLOTS || slots.value < 0 || slots.value > slots.maximum) {
		fprintf(stderr, "Unsupported touch ranges or slot count\n"); goto out;
	}
	count = slots.maximum + 1; slot = slots.value;
	/* evdev omits unchanged axes, including zero coordinates on first contact. */
	int values[SLOTS + 1];
	for (int axis = 0; axis < 2; axis++) {
		values[0] = axis ? ABS_MT_POSITION_Y : ABS_MT_POSITION_X;
		if (ioctl(input, EVIOCGMTSLOTS((count + 1) * sizeof(values[0])), values) < 0) {
			perror("EVIOCGMTSLOTS"); goto out;
		}
		for (int j = 0; j < count; j++) {
			if (axis) { points[j].y = values[j + 1]; points[j].valid_y = 1; }
			else { points[j].x = values[j + 1]; points[j].valid_x = 1; }
		}
	}
	c.fd = open(fb, O_RDWR);
	if (c.fd < 0) { perror(fb); goto out; }
	if (ioctl(c.fd, FBIOGET_FSCREENINFO, &c.fix) < 0 ||
	    ioctl(c.fd, FBIOGET_VSCREENINFO, &c.var) < 0) { perror("framebuffer info"); goto out; }
	if (c.fix.type != FB_TYPE_PACKED_PIXELS || c.fix.visual != FB_VISUAL_TRUECOLOR ||
	    (c.var.bits_per_pixel != 16 && c.var.bits_per_pixel != 24 && c.var.bits_per_pixel != 32) ||
	    !c.var.xres || !c.var.yres || c.var.xres > 16384 || c.var.yres > 16384 ||
	    c.var.grayscale || c.var.nonstd || !field_ok(c.var.red, c.var.bits_per_pixel) ||
	    !field_ok(c.var.green, c.var.bits_per_pixel) || !field_ok(c.var.blue, c.var.bits_per_pixel) ||
	    !field_ok(c.var.transp, c.var.bits_per_pixel)) {
		fprintf(stderr, "Unsupported framebuffer format\n"); goto out;
	}
	c.w = c.var.xres; c.h = c.var.yres; c.bytes = c.var.bits_per_pixel / 8;
	if (((uint64_t)c.var.xoffset + c.w) * c.bytes > c.fix.line_length ||
	    (uint64_t)c.var.yoffset + c.h > c.var.yres_virtual ||
	    ((uint64_t)c.var.yoffset + c.h) * c.fix.line_length > c.fix.smem_len ||
	    (uint64_t)c.w * c.h * c.bytes > SIZE_MAX) {
		fprintf(stderr, "Invalid framebuffer geometry\n"); goto out;
	}
	c.data = malloc((size_t)c.w * c.h * c.bytes);
	if (!c.data) { perror("malloc"); goto out; }
	c.ink = component(255, c.var.red) | component(255, c.var.green) |
		component(255, c.var.blue) | component(255, c.var.transp);
	printf("%s -> %s (%dx%d). White strokes on black.\n"
	       "Lift all fingers before starting. c: clear, q/Ctrl+C: exit.\n", argv[1], fb, c.w, c.h);
	fflush(stdout);
	sigemptyset(&action.sa_mask);
	if (sigaction(SIGINT, &action, NULL) || sigaction(SIGTERM, &action, NULL) ||
	    sigaction(SIGHUP, &action, NULL)) { perror("sigaction"); goto out; }
	keyboard = isatty(STDIN_FILENO);
	if (keyboard) {
		if (tcgetattr(STDIN_FILENO, &saved) < 0) { perror("tcgetattr"); goto out; }
		raw = saved; raw.c_lflag &= ~(ICANON | ECHO); raw.c_cc[VMIN] = 1; raw.c_cc[VTIME] = 0;
		if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) < 0) { perror("tcsetattr"); goto out; }
		term_changed = 1;
	}
	/* Keep fbcon text/cursor from repainting the drawing; restore on exit. */
	tty = open("/dev/tty1", O_RDWR | O_NOCTTY);
	if (tty >= 0 && ioctl(tty, KDGETMODE, &old_mode) == 0 && ioctl(tty, KDSETMODE, KD_GRAPHICS) == 0)
		mode_changed = 1;
	else
		fprintf(stderr, "Warning: could not suspend tty1 text rendering; console may overwrite drawing\n");
	if (clear(&c) < 0) goto out;
	while (!stop) {
		struct pollfd fds[2] = {{.fd = input, .events = POLLIN},
			{.fd = keyboard ? STDIN_FILENO : -1, .events = POLLIN}};
		int n = poll(fds, 2, -1);
		if (n < 0) { if (errno == EINTR) continue; perror("poll"); goto out; }
		if (fds[1].revents & POLLIN) {
			char key;
			if (read(STDIN_FILENO, &key, 1) == 1) {
				if (key == 'q' || key == 'Q') break;
				if (key == 'c' || key == 'C') {
					if (clear(&c) < 0) goto out;
					for (int i = 0; i < count; i++) points[i].previous = 0;
				}
			}
		}
		if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) break;
		if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) {
			fprintf(stderr, "Touch device disconnected\n"); goto out;
		}
		if (!(fds[0].revents & POLLIN)) continue;
		struct input_event events[64];
		ssize_t length = read(input, events, sizeof(events));
		if (length < 0 && errno == EINTR) continue;
		if (length <= 0 || (size_t)length % sizeof(events[0])) {
			fprintf(stderr, "Invalid touch event read\n"); goto out;
		}
		for (size_t i = 0; i < (size_t)length / sizeof(events[0]); i++) {
			struct input_event e = events[i];
			if (e.type == EV_SYN && e.code == SYN_DROPPED) {
				fprintf(stderr, "Touch events lost; lift fingers and restart\n"); goto out;
			}
			if (e.type == EV_ABS) {
				if (e.code == ABS_MT_SLOT) {
					if (e.value < 0 || e.value >= count) { fprintf(stderr, "Invalid slot\n"); goto out; }
					slot = e.value;
				} else if (e.code == ABS_MT_TRACKING_ID) {
					points[slot].active = e.value >= 0; points[slot].previous = 0;
				} else if (e.code == ABS_MT_POSITION_X) {
					points[slot].x = e.value; points[slot].valid_x = 1;
				} else if (e.code == ABS_MT_POSITION_Y) {
					points[slot].y = e.value; points[slot].valid_y = 1;
				}
			}
			if (e.type == EV_SYN && e.code == SYN_REPORT) {
				for (int j = 0; j < count; j++) {
					struct point *p = &points[j];
					if (!p->active || !p->valid_x || !p->valid_y) continue;
					int x = scale(p->x, ax, c.w), y = scale(p->y, ay, c.h);
					if (p->previous) line(&c, p->px, p->py, x, y);
					else dot(&c, x, y);
					p->px = x; p->py = y; p->previous = 1;
				}
				if (flush(&c) < 0) goto out;
			}
		}
	}
	result = EXIT_SUCCESS;
out:
	if (mode_changed) ioctl(tty, KDSETMODE, old_mode);
	if (term_changed) tcsetattr(STDIN_FILENO, TCSANOW, &saved);
	if (tty >= 0) close(tty);
	if (input >= 0) close(input);
	if (c.fd >= 0) close(c.fd);
	free(c.data);
	return stop ? EXIT_SUCCESS : result;
}
