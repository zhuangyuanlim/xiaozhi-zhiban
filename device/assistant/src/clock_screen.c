/**
 * @file clock_screen.c
 * @brief 待机时钟屏实现（屏幕时钟：时间 + 日期 + 天气）
 *
 * 原理：
 *  - 屏幕文字渲染由原厂 launcher 负责；sair 通过 send_async_msg("launcher")
 *    推送 0x233 + 事件5(字幕文本) 让 launcher 画字（即对话字幕同一通道）。
 *  - 本模块复用该通道，在空闲态(Idle)把「时间+日期+天气」当字幕推到屏幕。
 *  - 不抢占 /dev/fb0、不碰 framebuffer，与 launcher/字幕/表情完全共存。
 *
 * 依赖注入：
 *  - clock_screen_set_pusher(fn) 由 main.c 注入 sair_subtitle_push 的包装，
 *    避免本模块直接依赖 main.c 的 static 符号。
 *
 * 开关与参数：
 *  - 开关文件 /var/upgrade/.clock_screen_enable（内容首字符 '1' 启用）
 *  - 天气源 wttr.in（免费、无 key），格式 ?format=...&T 无颜色
 *  - 时钟文本每 60s 重推一次；天气每 30min 重拉一次；天气失败降级为不显示天气行
 */

#include "clock_screen.h"
#include "http_client.h"
#include "xiaozhi_config.h"
#include "plog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>

/* ---- 可调参数 ---- */
#define CLOCK_CFG_PATH        "/var/upgrade/.clock_screen_enable"
#define CLOCK_TEXT_MS         60000      /* 时钟文本刷新周期(毫秒) */
#define WEATHER_MS            1800000    /* 天气重拉周期(毫秒, 30min) */
#define WEATHER_URL_LEN       512

/* ---- 天气源：wttr.in（免费、无 key），使用 HTTPS（本 http_client 仅支持 TLS）----
 * 用简洁 ASCII 输出避免设备端中文编码/字体问题：
 *   %l  地点   %t  气温   %w  风   %h  湿度   %C  天气状况(英文文本)  */
#define WEATHER_URL_FMT       "https://wttr.in/?format=%%l+%%t+%%C&m"

/* ---- 内部状态 ---- */
/* 字幕推送回调（由 main.c 注入 sair_subtitle_push 包装） */
static clock_pusher_fn g_pusher = NULL;

static char   g_weather_buf[128];   /* 缓存天气文本，如 "北京 +8°C 晴" */
static uint64_t g_weather_ts = 0;    /* 上次拉取时刻(单调ms)，失败也更新以节流重试 */
static uint64_t g_last_text_ms = 0;  /* 上次推时钟文本时刻 */

/* ---- 单调毫秒时钟（与 main.c get_time_ms 同源实现，独立避免符号耦合） ---- */
static uint64_t clock_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- 开关读取 ---- */
int clock_screen_enabled(void)
{
    int fd = open(CLOCK_CFG_PATH, O_RDONLY);
    if (fd < 0)
        return 0;
    char buf[16] = {0};
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    return (n > 0 && buf[0] == '1');
}

/* ---- 推字幕回调注册 ---- */
void clock_screen_set_pusher(clock_pusher_fn fn)
{
    g_pusher = fn;
}

/* ---- 从 HTTP 响应提取天气文本（去换行/压缩空格） ---- */
static void weather_extract(const char *body, size_t len, char *out, int out_size)
{
    if (!body || len <= 0)
        return;
    int o = 0;
    int prev_space = 0;
    for (size_t i = 0; i < len && o < out_size - 1; i++)
    {
        char c = body[i];
        if (c == '\n' || c == '\r' || c == '\t')
            c = ' ';
        if (c == ' ')
        {
            if (prev_space || o == 0)
                continue; /* 去首部空格与连续空格 */
            prev_space = 1;
        }
        else
        {
            prev_space = 0;
        }
        out[o++] = c;
    }
    /* 去尾部空格 */
    while (o > 0 && out[o - 1] == ' ')
        o--;
    out[o] = '\0';
}

/* ---- 拉取天气（无阻塞风险：http_get 带内部超时） ---- */
static void weather_fetch(void)
{
    char url[WEATHER_URL_LEN];
    snprintf(url, sizeof(url), WEATHER_URL_FMT);

    /* 无论成功失败都更新时间戳，避免失败时每个 tick 都重试阻塞主循环 */
    g_weather_ts = clock_now_ms();

    http_response_t resp;
    memset(&resp, 0, sizeof(resp));
    int ret = http_get(url, NULL, &resp);
    if (ret == 0 && resp.body && resp.body_len > 0)
    {
        weather_extract(resp.body, resp.body_len, g_weather_buf, sizeof(g_weather_buf));
        PLOG_I("CLOCK", "天气已更新: %s", g_weather_buf);
    }
    else
    {
        PLOG_W("CLOCK", "天气拉取失败(ret=%d), 30分钟后重试", ret);
    }
    http_response_free(&resp);
}

/* ---- 组装时钟文本并推送 ---- */
static void clock_push(void)
{
    if (!g_pusher)
        return;

    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);

    /* 时间 + 日期 + 星期 */
    static const char *wd[] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    char line[SUBTITLE_MAX_LEN];
    int n = snprintf(line, sizeof(line),
                     "%02d:%02d  %d年%d月%d日 %s",
                     tm.tm_hour, tm.tm_min,
                     tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                     wd[tm.tm_wday]);

    /* 追加天气（若有缓存且未过期） */
    if (g_weather_buf[0])
    {
        n += snprintf(line + n, sizeof(line) - n, "  %s", g_weather_buf);
    }

    g_pusher(line);
    PLOG_D("CLOCK", "时钟屏刷新: %s", line);
}

/* ---- 主 tick ---- */
void clock_screen_tick(int is_idle)
{
    if (!is_idle)
        return;                 /* 非空闲态不打扰 */
    if (!g_pusher)
        return;

    uint64_t now = clock_now_ms();

    /* 天气：首次或过期则拉取 */
    if (g_weather_buf[0] == '\0' || now - g_weather_ts >= WEATHER_MS)
    {
        weather_fetch();
    }

    /* 时钟文本：每 60s 重推一次（首次立即推） */
    if (g_last_text_ms == 0 || now - g_last_text_ms >= CLOCK_TEXT_MS)
    {
        clock_push();
        g_last_text_ms = now;
    }
}
