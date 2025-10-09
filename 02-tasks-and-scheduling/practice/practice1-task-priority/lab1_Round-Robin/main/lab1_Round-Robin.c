#include <stdio.h>
#include <stdbool.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"

/* ===== Pins ===== */
#define LED_HIGH_PIN GPIO_NUM_16
#define LED_MED_PIN  GPIO_NUM_17
#define LED_LOW_PIN  GPIO_NUM_18
#define BUTTON_PIN   GPIO_NUM_23

static const char *TAG = "STEP1_PLUS_ROUNDROBIN";

/* ===== Shared flags / stats ===== */
static volatile bool     priority_test_running = false;
static volatile uint32_t high_task_count = 0;
static volatile uint32_t med_task_count  = 0;
static volatile uint32_t low_task_count  = 0;

/* ===== Utils ===== */
static inline void busy_loop(uint32_t iters, bool pet_wdt)
{
    volatile uint32_t d = 0;
    for (uint32_t i = 0; i < iters; i++) {
        d += i ^ (i << 1);
        if (pet_wdt && (i % 100000 == 0)) vTaskDelay(1);
    }
}

/* ===== Step 1: High / Med / Low Priority Tasks ===== */
static void high_priority_task(void *pv)
{
    ESP_LOGI(TAG, "High Priority Task started (prio=5)");
    while (1) {
        if (priority_test_running) {
            high_task_count++;
            gpio_set_level(LED_HIGH_PIN, 1);
            busy_loop(100000, false);
            gpio_set_level(LED_HIGH_PIN, 0);
            vTaskDelay(pdMS_TO_TICKS(200));
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

static void medium_priority_task(void *pv)
{
    ESP_LOGI(TAG, "Medium Priority Task started (prio=3)");
    while (1) {
        if (priority_test_running) {
            med_task_count++;
            gpio_set_level(LED_MED_PIN, 1);
            busy_loop(200000, false);
            gpio_set_level(LED_MED_PIN, 0);
            vTaskDelay(pdMS_TO_TICKS(300));
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

static void low_priority_task(void *pv)
{
    ESP_LOGI(TAG, "Low Priority Task started (prio=1)");
    while (1) {
        if (priority_test_running) {
            low_task_count++;
            gpio_set_level(LED_LOW_PIN, 1);
            busy_loop(500000, true);   // งานยาว: ใส่พักเล็กน้อยกัน WDT ใน busy_loop
            gpio_set_level(LED_LOW_PIN, 0);
            vTaskDelay(pdMS_TO_TICKS(500));
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

/* ===== Control: เริ่ม/หยุดรอบทดสอบ 10 วินาที + สรุปผล ===== */
static void control_task(void *pv)
{
    ESP_LOGI(TAG, "Control Task started (prio=4)");
    bool latch = false;

    while (1) {
        int level = gpio_get_level(BUTTON_PIN); // Pull-up: กด = 0
        if (level == 0 && !latch) {
            latch = true;
            ESP_LOGW(TAG, "=== START TEST (10s) ===");
            high_task_count = med_task_count = low_task_count = 0;
            priority_test_running = true;
            vTaskDelay(pdMS_TO_TICKS(10000));
            priority_test_running = false;

            ESP_LOGW(TAG, "=== RESULTS ===");
            ESP_LOGI(TAG, "High runs:   %" PRIu32, high_task_count);
            ESP_LOGI(TAG, "Medium runs: %" PRIu32, med_task_count);
            ESP_LOGI(TAG, "Low runs:    %" PRIu32, low_task_count);
            uint32_t total = high_task_count + med_task_count + low_task_count;
            if (total) {
                ESP_LOGI(TAG, "High  %%: %.1f", (100.0f * high_task_count) / total);
                ESP_LOGI(TAG, "Medium%%: %.1f", (100.0f * med_task_count)  / total);
                ESP_LOGI(TAG, "Low   %%: %.1f", (100.0f * low_task_count)   / total);
            }
            ESP_LOGI(TAG, "Press button again to rerun.");
        }
        if (level == 1) latch = false;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

/* ===== Step 2: Equal-priority Round-Robin (prio=2) ===== */
static inline void eq_work_slice(void)
{
    for (int i = 0; i < 300000; i++) {
        volatile int dummy = i;
        (void)dummy;
    }
}

static void equal_priority_task(void *pvParameters)
{
    int task_id = (int)(intptr_t)pvParameters;
    ESP_LOGI(TAG, "[EQ%d] started (prio=2)", task_id);

    while (1) {
        if (priority_test_running) {
            ESP_LOGI(TAG, "[EQ%d] running", task_id);
            eq_work_slice();           // ไม่ yield เอง เพื่อโชว์การสลับด้วย time slice
        }
        vTaskDelay(1);                 // ✅ ปลอดภัยต่อ WDT และให้ idle ได้รัน; อยากเพียวๆให้คอมเมนต์บรรทัดนี้
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== Step1 + Round-Robin Demo ===");

    // LEDs
    gpio_config_t leds = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << LED_HIGH_PIN) | (1ULL << LED_MED_PIN) | (1ULL << LED_LOW_PIN),
        .pull_down_en = 0,
        .pull_up_en = 0,
    };
    gpio_config(&leds);
    gpio_set_level(LED_HIGH_PIN, 0);
    gpio_set_level(LED_MED_PIN, 0);
    gpio_set_level(LED_LOW_PIN, 0);

    // Button (pull-up)
    gpio_config_t btn = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BUTTON_PIN),
        .pull_down_en = 0,
        .pull_up_en = 1,
    };
    gpio_config(&btn);

    // Step 1 tasks
    xTaskCreatePinnedToCore(high_priority_task,   "HighPrio", 3072, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(medium_priority_task, "MedPrio",  3072, NULL, 3, NULL, 0);
    xTaskCreatePinnedToCore(low_priority_task,    "LowPrio",  3072, NULL, 1, NULL, 1);
    xTaskCreate(control_task, "Control", 3072, NULL, 4, NULL);

    // Step 2 tasks (prio=2) — pin ไว้ core เดียวกันเพื่อโชว์ Round-Robin ชัดเจน
    xTaskCreatePinnedToCore(equal_priority_task, "EQ1", 2048, (void*)1, 2, NULL, 0);
    xTaskCreatePinnedToCore(equal_priority_task, "EQ2", 2048, (void*)2, 2, NULL, 0);
    xTaskCreatePinnedToCore(equal_priority_task, "EQ3", 2048, (void*)3, 2, NULL, 0);

    ESP_LOGI(TAG, "Press button (GPIO%d) to run 10s test. LEDs: 16=High,17=Med,18=Low", BUTTON_PIN);
}
