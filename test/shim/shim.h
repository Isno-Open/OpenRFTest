/* Le strict necessaire d'ESP-IDF pour executer ctrl.c sur poste. L'horloge et la fausse radio sont dans test_ctrl.c. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
typedef void *SemaphoreHandle_t;
#define portMAX_DELAY 0
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
#define xSemaphoreCreateRecursiveMutex() ((void *)1)
extern int lock_depth;   /* tout acces a une radio doit se faire verrou pris */
#define xSemaphoreTakeRecursive(l, t) ((void)(l), lock_depth++)
#define xSemaphoreGiveRecursive(l) ((void)(l), lock_depth--)
void vTaskDelay(int ms);
int xTaskCreate(void (*fn)(void *), const char *name, int stack, void *arg, int prio, void *out);
int64_t esp_timer_get_time(void);
#define GPIO_MODE_OUTPUT 1
#define gpio_set_level(p, v) ((void)(p), (void)(v))
#define gpio_set_direction(p, v) ((void)(p), (void)(v))
enum { LEDC_LOW_SPEED_MODE, LEDC_TIMER_8_BIT, LEDC_TIMER_0, LEDC_AUTO_CLK };
typedef struct { int speed_mode, duty_resolution, timer_num, freq_hz, clk_cfg; } ledc_timer_config_t;
typedef struct { int gpio_num, speed_mode, channel, timer_sel, duty; struct { int output_invert; } flags; } ledc_channel_config_t;
#define ledc_timer_config(c) ((void)(c))
#define ledc_channel_config(c) ((void)(c))
#define ledc_set_duty(m, c, d) ((void)(d))
#define ledc_update_duty(m, c) ((void)0)
