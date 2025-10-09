#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "esp_log.h"

#define LED_RUNNING   GPIO_NUM_2     // Running state
#define LED_READY     GPIO_NUM_4     // Ready state
#define LED_BLOCKED   GPIO_NUM_5     // Blocked state
#define LED_SUSPENDED GPIO_NUM_18    // Suspended state

#define BUTTON1_PIN   GPIO_NUM_0     // Suspend/Resume (มี pull-up ภายใน)
#define BUTTON2_PIN   GPIO_NUM_35    // Give semaphore (ไม่มี pull-up ภายใน)

static const char *TAG = "TASK_STATES_S1";

/* ===== Handles ===== */
static TaskHandle_t state_demo_task_handle = NULL;
static TaskHandle_t control_task_handle    = NULL;

/* ===== Semaphore (blocked demo) ===== */
static SemaphoreHandle_t demo_semaphore = NULL;

/* ===== State names ===== */
static const char* state_names[] = {
    "Running", "Ready", "Blocked", "Suspended", "Deleted", "Invalid"
};

static inline const char* get_state_name(eTaskState s) {
    return (s <= eDeleted) ? state_names[s] : state_names[5];
}

/* ===== Tasks ===== */
static void state_demo_task(void *pvParameters)
{
    ESP_LOGI(TAG, "State Demo Task started (prio=3)");
    int cycle = 0;

    while (1) {
        cycle++;
        ESP_LOGI(TAG, "=== Cycle %d ===", cycle);

        // State 1: RUNNING
        ESP_LOGI(TAG, "Task is RUNNING");
        gpio_set_level(LED_RUNNING, 1);
        gpio_set_level(LED_READY, 0);
        gpio_set_level(LED_BLOCKED, 0);
        gpio_set_level(LED_SUSPENDED, 0);

        for (int i = 0; i < 1000000; i++) {
            volatile int dummy = i * 2; (void)dummy;
        }

        // State 2: READY (yield ให้ task prio เท่ากันวิ่ง)
        ESP_LOGI(TAG, "Task will be READY (yield to equal-prio)");
        gpio_set_level(LED_RUNNING, 0);
        gpio_set_level(LED_READY, 1);
        taskYIELD();
        vTaskDelay(pdMS_TO_TICKS(100)); // กลับมาแว้บหนึ่งใน Ready

        // State 3: BLOCKED (รอ semaphore)
        ESP_LOGI(TAG, "Task will be BLOCKED (waiting semaphore)");
        gpio_set_level(LED_READY, 0);
        gpio_set_level(LED_BLOCKED, 1);

        if (xSemaphoreTake(demo_semaphore, pdMS_TO_TICKS(2000)) == pdTRUE) {
            ESP_LOGI(TAG, "Got semaphore -> RUNNING again");
            gpio_set_level(LED_BLOCKED, 0);
            gpio_set_level(LED_RUNNING, 1);
            vTaskDelay(pdMS_TO_TICKS(500));
        } else {
            ESP_LOGI(TAG, "Semaphore timeout, continue...");
            gpio_set_level(LED_BLOCKED, 0);
        }

        // State 4: BLOCKED (ด้วย vTaskDelay)
        ESP_LOGI(TAG, "Task is BLOCKED (vTaskDelay)");
        gpio_set_level(LED_RUNNING, 0);
        gpio_set_level(LED_BLOCKED, 1);
        vTaskDelay(pdMS_TO_TICKS(1000));
        gpio_set_level(LED_BLOCKED, 0);

        // การ Suspend จะถูกทำโดย control_task
    }
}

static void ready_state_demo_task(void *pvParameters)
{
    ESP_LOGI(TAG, "Ready State Demo Task started (prio=3)");
    while (1) {
        ESP_LOGI(TAG, "Ready demo task RUNNING");
        for (int i = 0; i < 100000; i++) {
            volatile int d = i; (void)d;
        }
        vTaskDelay(pdMS_TO_TICKS(150));
    }
}

static void control_task(void *pvParameters)
{
    ESP_LOGI(TAG, "Control Task started (prio=4)");
    bool suspended = false;
    int  control_cycle = 0;

    while (1) {
        control_cycle++;

        // BUTTON1 (GPIO0) — Suspend/Resume
        if (gpio_get_level(BUTTON1_PIN) == 0) {
            vTaskDelay(pdMS_TO_TICKS(50)); // debounce
            if (!suspended) {
                ESP_LOGW(TAG, "=== SUSPEND StateDemo ===");
                vTaskSuspend(state_demo_task_handle);
                gpio_set_level(LED_SUSPENDED, 1);
                gpio_set_level(LED_RUNNING, 0);
                gpio_set_level(LED_READY, 0);
                gpio_set_level(LED_BLOCKED, 0);
                suspended = true;
            } else {
                ESP_LOGW(TAG, "=== RESUME StateDemo ===");
                vTaskResume(state_demo_task_handle);
                gpio_set_level(LED_SUSPENDED, 0);
                suspended = false;
            }
            while (gpio_get_level(BUTTON1_PIN) == 0) vTaskDelay(pdMS_TO_TICKS(10));
        }

        // BUTTON2 (GPIO35) — Give semaphore (ต้องมี pull-up ภายนอกหรือกดลง GND)
        if (gpio_get_level(BUTTON2_PIN) == 0) {
            vTaskDelay(pdMS_TO_TICKS(50)); // debounce
            ESP_LOGW(TAG, "=== GIVE SEMAPHORE ===");
            xSemaphoreGive(demo_semaphore);
            while (gpio_get_level(BUTTON2_PIN) == 0) vTaskDelay(pdMS_TO_TICKS(10));
        }

        // รายงานสถานะทุก ~3 วินาที
        if (control_cycle % 30 == 0) {
            eTaskState s = eTaskGetState(state_demo_task_handle);
            UBaseType_t prio = uxTaskPriorityGet(state_demo_task_handle);
            UBaseType_t stack_rem = uxTaskGetStackHighWaterMark(state_demo_task_handle);
            ESP_LOGI(TAG, "[Report] StateDemo: state=%s prio=%u stack=%u bytes",
                     get_state_name(s), (unsigned)prio, (unsigned)(stack_rem * sizeof(StackType_t)));
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* ===== app_main ===== */
void app_main(void)
{
    ESP_LOGI(TAG, "=== FreeRTOS Task States — Step 1 ===");

    // LEDs
    gpio_config_t leds = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << LED_RUNNING) | (1ULL << LED_READY) |
                        (1ULL << LED_BLOCKED) | (1ULL << LED_SUSPENDED),
        .pull_down_en = 0,
        .pull_up_en = 0,
    };
    gpio_config(&leds);
    gpio_set_level(LED_RUNNING, 0);
    gpio_set_level(LED_READY, 0);
    gpio_set_level(LED_BLOCKED, 0);
    gpio_set_level(LED_SUSPENDED, 0);

    // BUTTON1 (GPIO0) — มี pull-up
    gpio_config_t btn1 = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BUTTON1_PIN),
        .pull_up_en = 1,
        .pull_down_en = 0,
    };
    gpio_config(&btn1);

    // BUTTON2 (GPIO35) — ไม่มี pull-up ภายใน
    gpio_config_t btn2 = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BUTTON2_PIN),
        .pull_up_en = 0,    // ⭐ ต้องใช้ pull-up ภายนอกถ้าต้องการโหมด active-low
        .pull_down_en = 0,
    };
    gpio_config(&btn2);

    // Binary semaphore
    demo_semaphore = xSemaphoreCreateBinary();
    if (!demo_semaphore) {
        ESP_LOGE(TAG, "Failed to create semaphore");
        return;
    }

    ESP_LOGI(TAG, "LED: 2=Running, 4=Ready, 5=Blocked, 18=Suspended");
    ESP_LOGI(TAG, "BTN: GPIO0=Susp/Resume, GPIO35=Give semaphore (need ext pull-up)");

    // Create tasks
    xTaskCreate(state_demo_task,       "StateDemo", 4096, NULL, 3, &state_demo_task_handle);
    xTaskCreate(ready_state_demo_task, "ReadyDemo", 2048, NULL, 3, NULL);
    xTaskCreate(control_task,          "Control",   3072, NULL, 4, &control_task_handle);
}
