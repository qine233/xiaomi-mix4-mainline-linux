// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal freestanding aarch64 test-pattern generator for the Odin bring-up
 * framebuffer (/dev/fb0: 1080x2400 XRGB8888, stride 4352 bytes, i.e. 1088 px).
 *
 * Writes patterns through write(/dev/fb0) so the fbdev deferred-I/O damage
 * path triggers a DRM atomic commit, and verifies the readback from fb memory.
 * Output goes to /dev/ttyGS0 and /mnt/logfs/fb-pattern.log.  Do not write to
 * /dev/kmsg here because kernel console output would draw text onto tty0.
 */

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;
typedef long s64;

#define FB_W		1080
#define FB_PITCH_PX	1088
#define FB_H		2400
#define FB_STRIDE	(FB_PITCH_PX * 4)
#define FB_BYTES	((u64)FB_STRIDE * FB_H)
#define CHUNK		65536

#define AT_FDCWD	-100
#define O_WRONLY	1
#define O_CREAT		0100
#define O_TRUNC		01000
#define O_NONBLOCK	04000

#define SYS_openat	56
#define SYS_close	57
#define SYS_lseek	62
#define SYS_read	63
#define SYS_write	64
#define SYS_exit_group	94
#define SYS_nanosleep	101

struct timespec {
	s64 tv_sec;
	s64 tv_nsec;
};

static u32 frame[FB_H * FB_PITCH_PX] __attribute__((aligned(16)));
static u8 cmpbuf[CHUNK] __attribute__((aligned(16)));
static u8 row_has[FB_H];

static inline long syscall4(long n, long a0, long a1, long a2, long a3)
{
	register long x8 __asm__("x8") = n;
	register long x0 __asm__("x0") = a0;
	register long x1 __asm__("x1") = a1;
	register long x2 __asm__("x2") = a2;
	register long x3 __asm__("x3") = a3;

	__asm__ volatile("svc #0"
			 : "+r"(x0)
			 : "r"(x8), "r"(x1), "r"(x2), "r"(x3)
			 : "memory");
	return x0;
}

static inline long sc_openat(const char *path, int flags, int mode)
{
	return syscall4(SYS_openat, AT_FDCWD, (long)path, flags, mode);
}

static inline long sc_write(int fd, const void *buf, u64 len)
{
	return syscall4(SYS_write, fd, (long)buf, len, 0);
}

static inline long sc_read(int fd, void *buf, u64 len)
{
	return syscall4(SYS_read, fd, (long)buf, len, 0);
}

static inline long sc_lseek(int fd, long off, int whence)
{
	return syscall4(SYS_lseek, fd, off, whence, 0);
}

static void sleep_ms(long ms)
{
	struct timespec ts;

	ts.tv_sec = ms / 1000;
	ts.tv_nsec = (ms % 1000) * 1000000L;
	syscall4(SYS_nanosleep, (long)&ts, 0, 0, 0);
}

#define MAX_OUT 3
static int out_fd[MAX_OUT];
static int out_cnt;

static char lbuf[512];
static int llen;

static void lreset(void)
{
	llen = 0;
}

static void lstr(const char *s)
{
	while (*s && llen < (int)sizeof(lbuf) - 2)
		lbuf[llen++] = *s++;
}

static void lu32(u32 v)
{
	char tmp[12];
	int i = 0;

	if (!v) {
		lstr("0");
		return;
	}
	while (v) {
		tmp[i++] = '0' + (v % 10);
		v /= 10;
	}
	while (i && llen < (int)sizeof(lbuf) - 2)
		lbuf[llen++] = tmp[--i];
}

static void lhex(u32 v)
{
	static const char hex[] = "0123456789abcdef";
	int i;

	lstr("0x");
	for (i = 28; i >= 0; i -= 4)
		if (llen < (int)sizeof(lbuf) - 2)
			lbuf[llen++] = hex[(v >> i) & 0xf];
}

static void lflush(void)
{
	int i;

	lbuf[llen++] = '\n';
	for (i = 0; i < out_cnt; i++) {
		long ret;

		do {
			ret = sc_write(out_fd[i], lbuf, llen);
		} while (ret < 0 && ret == -4 /* -EINTR */);
	}
	lreset();
}

static inline u32 rgb(u32 r, u32 g, u32 b)
{
	return (r << 16) | (g << 8) | b;
}

enum {
	P_WHITE = 0,
	P_RED,
	P_GREEN,
	P_BLUE,
	P_VSTRIPE,
	P_HSLICE12,
	P_CHECKER16,
	P_QUAD,
	P_COUNT,
};

static const char *const pat_names[P_COUNT] = {
	"white", "red", "green", "blue",
	"vstripe8", "hslice12", "checker16", "quad",
};

static const u32 bar_colors[8] = {
	0x00ffffff, 0x00ffff00, 0x0000ffff, 0x0000ff00,
	0x00ff00ff, 0x00ff0000, 0x000000ff, 0x00000000,
};

static void gen_pattern(int pat)
{
	static const u32 hcolors[8] = {
		0x00ff0000, 0x0000ff00, 0x000000ff, 0x00ffff00,
		0x00ff00ff, 0x0000ffff, 0x00ffffff, 0x00000000,
	};
	u32 y, x;

	for (y = 0; y < FB_H; y++) {
		u32 *row = &frame[y * FB_PITCH_PX];
		u32 color = 0;

		for (x = 0; x < FB_W; x++) {
			switch (pat) {
			case P_WHITE:
				color = 0x00ffffff;
				break;
			case P_RED:
				color = 0x00ff0000;
				break;
			case P_GREEN:
				color = 0x0000ff00;
				break;
			case P_BLUE:
				color = 0x000000ff;
				break;
			case P_VSTRIPE:
				color = bar_colors[(x * 8) / FB_W];
				break;
			case P_HSLICE12:
				color = hcolors[(y / 12) % 8];
				break;
			case P_CHECKER16:
				color = (((x / 16) + (y / 16)) & 1) ?
					0x00ffffff : 0x00000000;
				break;
			case P_QUAD:
				if (y < FB_H / 2)
					color = (x < FB_W / 2) ?
						0x00ff0000 : 0x0000ff00;
				else
					color = (x < FB_W / 2) ?
						0x000000ff : 0x00ffffff;
				break;
			}
			row[x] = color;
		}
		/* Padding pixels x >= 1080 stay zero. */
		for (; x < FB_PITCH_PX; x++)
			row[x] = 0;
	}
}

static long fb_write_full(int fb)
{
	sc_lseek(fb, 0, 0);
	return sc_write(fb, frame, FB_BYTES);
}

static u32 fb_verify(int fb, u64 *first_bad, u32 *exp, u32 *got)
{
	u64 off = 0;
	u32 mism = 0;

	*first_bad = ~0ULL;
	*exp = 0;
	*got = 0;
	sc_lseek(fb, 0, 0);
	while (off < FB_BYTES) {
		u64 len = FB_BYTES - off;
		long n, i;

		if (len > CHUNK)
			len = CHUNK;
		n = sc_read(fb, cmpbuf, len);
		if (n <= 0)
			break;
		for (i = 0; i + 4 <= n; i += 4) {
			u32 e = *(const u32 *)((const u8 *)frame + off + i);
			u32 g = *(const u32 *)(cmpbuf + i);

			if (e != g) {
				if (!mism) {
					*first_bad = off + i;
					*exp = e;
					*got = g;
				}
				mism++;
			}
		}
		off += n;
	}
	return mism;
}

static void fb_stats(int fb)
{
	u64 off = 0;
	u32 i;
	u32 nonzero = 0, colored = 0;
	u32 rows = 0, colored_rows = 0;
	u32 first_row = 0xffffffff, last_row = 0;

	for (i = 0; i < FB_H; i++)
		row_has[i] = 0;

	sc_lseek(fb, 0, 0);
	while (off < FB_BYTES) {
		u64 len = FB_BYTES - off;
		long n, j;

		if (len > CHUNK)
			len = CHUNK;
		n = sc_read(fb, cmpbuf, len);
		if (n <= 0)
			break;
		for (j = 0; j + 4 <= n; j += 4) {
			u32 pix = *(const u32 *)(cmpbuf + j);
			u32 c = pix & 0xffffff;

			if (!c)
				continue;
			nonzero++;
			{
				u32 y = (u32)((off + j) / FB_STRIDE);
				u32 r = (c >> 16) & 0xff;
				u32 g = (c >> 8) & 0xff;
				u32 b = c & 0xff;

				if (y < FB_H)
					row_has[y] = 1;
				if (r != g || g != b)
					colored++;
			}
		}
		off += n;
	}

	for (i = 0; i < FB_H; i++) {
		if (!row_has[i])
			continue;
		rows++;
		if (i < first_row)
			first_row = i;
		last_row = i;
	}

	lreset();
	lstr("initial-fb: nonzero_rgb=");
	lu32(nonzero);
	lstr(" colored=");
	lu32(colored);
	lstr(" content_rows=");
	lu32(rows);
	lstr(" first_row=");
	lu32(first_row);
	lstr(" last_row=");
	lu32(last_row);
	lflush();
}

static void run_patterns(int fb)
{
	int pat;

	for (pat = 0; pat < P_COUNT; pat++) {
		u64 first_bad;
		u32 exp, got, mism;
		long written;

		gen_pattern(pat);

		lreset();
		lstr("pattern ");
		lstr(pat_names[pat]);
		lstr(": display");
		lflush();

		written = fb_write_full(fb);
		sleep_ms(150);
		mism = fb_verify(fb, &first_bad, &exp, &got);

		lreset();
		lstr("pattern ");
		lstr(pat_names[pat]);
		lstr(": written=");
		lu32(written > 0 ? (u32)written : 0);
		lstr(" mismatches=");
		lu32(mism);
		if (mism) {
			lstr(" first_bad=");
			lu32((u32)first_bad);
			lstr(" exp=");
			lhex(exp);
			lstr(" got=");
			lhex(got);
		}
		lflush();

		sleep_ms(3850);
	}
}

__attribute__((noreturn)) void _start(void)
{
	int fb, tty, log;

	fb = (int)sc_openat("/dev/fb0", O_WRONLY, 0);
	tty = (int)sc_openat("/dev/ttyGS0", O_WRONLY | O_NONBLOCK, 0);
	log = (int)sc_openat("/mnt/logfs/fb-pattern.log",
			     O_WRONLY | O_CREAT | O_TRUNC, 0644);

	if (tty >= 0)
		out_fd[out_cnt++] = tty;
	if (log >= 0)
		out_fd[out_cnt++] = log;
	if (!out_cnt)
		out_fd[out_cnt++] = 1;

	if (fb < 0) {
		lreset();
		lstr("fbpattern: open /dev/fb0 failed: ");
		lu32((u32)(-fb));
		lflush();
		syscall4(SYS_exit_group, 1, 0, 0, 0);
		for (;;)
			;
	}

	fb_stats(fb);
	run_patterns(fb);

	lreset();
	lstr("fbpattern: done");
	lflush();

	if (tty >= 0)
		syscall4(SYS_close, tty, 0, 0, 0);
	if (log >= 0)
		syscall4(SYS_close, log, 0, 0, 0);
	syscall4(SYS_close, fb, 0, 0, 0);
	syscall4(SYS_exit_group, 0, 0, 0, 0);
	for (;;)
		;
}
