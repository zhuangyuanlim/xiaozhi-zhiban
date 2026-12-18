/**
 * @file clock_screen.h
 * @brief 待机时钟屏（屏幕时钟：时间 + 日期 + 天气）
 *
 * 设计口径：
 *  - 复用 sair 现有的字幕通道 sair_subtitle_push()，把「时间+日期+天气」
 *    当作字幕文本推到原厂 launcher 渲染（0x233 + 事件5），零抢占 /dev/fb0，
 *    与 launcher / 字幕 / 表情完全共存。
 *  - 仅在空闲态(Idle)生效：对话进行中(LISTENING/SPEAKING 等)不刷新、不打扰。
 *  - 天气通过 http_get() 拉取（wttr.in 免费接口，无 key），缓存 N 分钟。
 *  - 开关：/var/upgrade/.clock_screen_enable 内容首字符为 '1' 时启用；
 *    可逆（删文件即关），与项目既有 .boot_push_disable 文件开关风格一致。
 *  - 刷新节流：时钟文本每 1 分钟重推一次；天气每 30 分钟重拉一次。
 */

#ifndef CLOCK_SCREEN_H
#define CLOCK_SCREEN_H

#ifdef __cplusplus
extern "C" {
#endif

/** 字幕推送回调类型（由 main.c 注入 sair_subtitle_push 的包装） */
typedef void (*clock_pusher_fn)(const char *text);

/**
 * @brief 注入字幕推送回调（必须在使用 clock_screen_tick 前调用一次）
 * @param fn  推送函数指针；传 NULL 则禁用推送
 */
void clock_screen_set_pusher(clock_pusher_fn fn);

/**
 * @brief 判断时钟屏是否启用（读 /var/upgrade/.clock_screen_enable）
 * @return 1=启用 0=禁用
 */
int clock_screen_enabled(void);

/**
 * @brief 待机时钟 tick（主循环周期调用，内部节流）
 * @param is_idle  当前是否处于空闲态(Idle)；非 Idle 时本函数直接返回
 *
 * 由主循环在 subtitle_typing_tick() 之后调用；内部自行节流，
 * 调用方无需关心频率。
 */
void clock_screen_tick(int is_idle);

#ifdef __cplusplus
}
#endif

#endif /* CLOCK_SCREEN_H */
