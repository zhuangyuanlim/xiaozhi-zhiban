/*
 * fb_test.c — 最小 framebuffer 可行性验证程序
 *
 * 目的：验证在智伴1X (OWL, Linux 3.10) 上，普通进程能否打开并写入 /dev/fb0，
 *      以及写入后画面是否会被原厂 launcher 立即覆盖。
 *
 * 行为：
 *   1. 打开 /dev/fb0，读取分辨率/bpp/格式
 *   2. 把这些信息写到 /var/upgrade/.fb_info（供远程通过 /api/files/download 读取）
 *   3. mmap fb0，把整屏涂成红色，持续 5 秒
 *   4. 退出
 *
 * 编译：随 sair 一起交叉编译（加入 build.sh），部署后手动执行一次即可。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/fb.h>

int main(void)
{
    const char *dev = "/dev/fb0";
    int fd = open(dev, O_RDWR);
    if (fd < 0) {
        /* 若 fb0 不存在，尝试列出可能的 fb 设备名 */
        char alt[64];
        snprintf(alt, sizeof(alt), "open %s failed errno=%d", dev, errno);
        int info_fd = open("/var/upgrade/.fb_info", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (info_fd >= 0) {
            write(info_fd, alt, strlen(alt));
            close(info_fd);
        }
        return 1;
    }

    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) < 0) {
        perror("FBIOGET_VSCREENINFO");
        close(fd);
        return 1;
    }
    if (ioctl(fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        perror("FBIOGET_FSCREENINFO");
        close(fd);
        return 1;
    }

    /* 写规格到文件，供远程读取 */
    char info[512];
    int n = snprintf(info, sizeof(info),
        "dev=%s\n"
        "res=%dx%d\n"
        "bpp=%d\n"
        "red=%d/%d/%d\n"
        "green=%d/%d/%d\n"
        "blue=%d/%d/%d\n"
        "transp=%d/%d/%d\n"
        "smem_len=%d\n"
        "line_length=%d\n"
        "visual=%d\n",
        dev,
        vinfo.xres, vinfo.yres,
        vinfo.bits_per_pixel,
        vinfo.red.offset, vinfo.red.length, vinfo.red.msb_right,
        vinfo.green.offset, vinfo.green.length, vinfo.green.msb_right,
        vinfo.blue.offset, vinfo.blue.length, vinfo.blue.msb_right,
        vinfo.transp.offset, vinfo.transp.length, vinfo.transp.msb_right,
        finfo.smem_len, finfo.line_length, finfo.visual);
    int info_fd = open("/var/upgrade/.fb_info", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (info_fd >= 0) {
        write(info_fd, info, n);
        close(info_fd);
    }

    /* 用 smem_len 作为 mmap 大小（比 yres*line_length 更准确，兼容双缓冲） */
    size_t screensize = finfo.smem_len;
    if (screensize == 0)
        screensize = (size_t)vinfo.yres * finfo.line_length;

    fprintf(stderr, "mmap size=%zu\n", screensize);
    unsigned char *fbp = (unsigned char *)mmap(0, screensize, PROT_READ | PROT_WRITE,
                                                MAP_SHARED, fd, 0);
    if (fbp == MAP_FAILED) {
        perror("mmap");
        close(fd);
        return 1;
    }
    fprintf(stderr, "mmap ok, fbp=%p\n", (void *)fbp);

    int bpp = vinfo.bits_per_pixel;
    int bytespp = bpp / 8;
    /* 三色循环，每 3 秒换色，持续约 30 秒，便于远程观察画面是否变化/被覆盖 */
    unsigned short colors[3] = {0xF800, 0x07E0, 0x001F}; /* 红 绿 蓝 (RGB565) */
    int round;
    for (round = 0; round < 10; round++) {
        unsigned short c = colors[round % 3];
        int x, y;
        for (y = 0; y < vinfo.yres; y++) {
            for (x = 0; x < vinfo.xres; x++) {
                long loc = (x + vinfo.xoffset) * bytespp + (y + vinfo.yoffset) * finfo.line_length;
                if (loc + bytespp > (long)screensize)
                    continue;
                if (bpp == 16) {
                    *(unsigned short *)(fbp + loc) = c;
                } else if (bpp == 32) {
                    unsigned int c32 = (c == 0xF800) ? 0x00FF0000 : (c == 0x07E0) ? 0x0000FF00 : 0x000000FF;
                    *(unsigned int *)(fbp + loc) = c32;
                }
            }
        }
        fprintf(stderr, "第%d轮: 颜色0x%04x 绘制完成\n", round + 1, c);
        sleep(3);
    }

    munmap(fbp, screensize);
    close(fd);
    return 0;
}
