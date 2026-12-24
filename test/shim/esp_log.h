#pragma once
extern int log_lines;
#define ESP_LOGE(tag, ...) ((void)(tag), log_lines++)
