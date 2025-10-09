#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "esp_log.h"

// ===== Pins =====
#define LED_RUNNING    GPIO_NUM_2    // แสดง RUNNING
#define LED_READY      GPIO_NUM_4    // แสดง READY
#define LED_BLOCKED    GPIO_NUM_5    // แสดง BLOCKED
#define LED_SUSPENDED  GPIO_NUM_18   // แสดง SUSPENDED

#define BUTTON1_PIN    GPIO_NUM_0    // Suspend/Resume (มี internal pull-up)
#define BUTTON2_PIN    GPIO_NUM_35   // Give semaphore (input-only, ไม่มี internal pull-up)

static const char *TAG = "TASK_STATES_S2";

// ===== Handles =====
static TaskHandle_t state_demo_task_handle  = NULL;
static TaskHandle_t ready_state_demo_handle = NULL;
static TaskHandle_t control_task_handle     = NULL;
static TaskHandle_t external_delete_handle  = NULL;

// ===== Sync =====
static SemaphoreHandle_t demo_semaphore = NULL;

// ===== State names (ใช้งานเสริมได้) =====
static const char* state_names[] = {
    "Running","Ready","Blocked","Suspended","Deleted","Invalid"
};
static inline const char* get_state_name(eTaskState s){
    return (s <= eDeleted) ? state_names[s] : state_names[5];
}

// ===== Helper =====
static inline void leds_off(void){
    gpio_set_level(LED_RUNNING,   0);
    gpio_set_level(LED_READY,     0);
    gpio_set_level(LED_BLOCKED,   0);
    gpio_set_level(LED_SUSPENDED, 0);
}

/* ================================
 * Step1 tasks (พื้นฐานของสถานะ)
 * ================================ */
static void state_demo_task(void *pv)
{
    ESP_LOGI(TAG, "State Demo Task started (prio=3)");
    int cycle = 0;

    while (1) {
        cycle++;
        ESP_LOGI(TAG, "=== Cycle %d ===", cycle);

        // --- RUNNING ---
        leds_off();
        gpio_set_level(LED_RUNNING, 1);
        ESP_LOGI(TAG, "RUNNING: heavy work");
        for (int i = 0; i < 1000000; i++) {
            volatile int d = i * 2; (void)d;
            if ((i & 0x3FFFF) == 0) taskYIELD(); // กัน WDT/เปิดโอกาสให้สลับคิว
        }

        // --- READY ---
        // โชว์สถานะ READY ด้วยการยอมสลับให้ task prio เท่ากันมารัน (taskYIELD)
        leds_off();
        gpio_set_level(LED_READY, 1);
        ESP_LOGI(TAG, "READY: yielding to equal-priority task");
        taskYIELD();   // กลับมาจุดเดิมแล้วถือว่า RUNNING อีกครั้ง
        gpio_set_level(LED_READY, 0);

        // --- BLOCKED (รอ semaphore) ---
        gpio_set_level(LED_BLOCKED, 1);
        ESP_LOGI(TAG, "BLOCKED: waiting semaphore (2s)");
        if (xSemaphoreTake(demo_semaphore, pdMS_TO_TICKS(2000)) == pdTRUE) {
            // ได้ semaphore -> RUNNING ชั่วครู่
            gpio_set_level(LED_BLOCKED, 0);
            gpio_set_level(LED_RUNNING, 1);
            ESP_LOGI(TAG, "Got semaphore -> RUNNING short work");
            vTaskDelay(pdMS_TO_TICKS(500));
        } else {
            ESP_LOGI(TAG, "Semaphore timeout");
            gpio_set_level(LED_BLOCKED, 0);
        }

        // --- BLOCKED (ด้วย vTaskDelay) ---
        gpio_set_level(LED_BLOCKED, 1);
        ESP_LOGI(TAG, "BLOCKED: vTaskDelay(1000ms)");
        vTaskDelay(pdMS_TO_TICKS(1000));
        gpio_set_level(LED_BLOCKED, 0);

        // สังเกต: การ Suspend/Resume จะถูกควบคุมโดย control_task
    }
}

static void ready_state_demo_task(void *pv)
{
    ESP_LOGI(TAG, "Ready State Demo started (prio=3)");
    while (1) {
        // งานเบา ๆ เพื่อให้เห็นการสลับกับ StateDemo เมื่อถูก yield
        for (int i = 0; i < 100000; i++) {
            volatile int d = i; (void)d;
        }
        vTaskDelay(pdMS_TO_TICKS(150));
    }
}

/* =======================================
 * Step2: Self-deleting & External-delete
 * ======================================= */
static void self_deleting_task(void *pv)
{
    int *lifetime = (int*)pv;
    int t = lifetime ? *lifetime : 10;
    ESP_LOGI(TAG, "Self-delete lifetime = %d s", t);
    for (int i = t; i > 0; --i) {
        ESP_LOGI(TAG, "Self-delete countdown: %d", i);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(TAG, "Self-delete -> DELETED");
    vTaskDelete(NULL); // เข้าสู่ Deleted state
}

static void external_delete_task(void *pv)
{
    int count = 0;
    ESP_LOGI(TAG, "External-delete task started (prio=2)");
    while (1) {
        ESP_LOGI(TAG, "ExtDelete running: %d", count++);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* ================================
 * Control task
 * ================================ */
static void control_task(void *pv)
{
    ESP_LOGI(TAG, "Control Task started (prio=4)");
    bool suspended = false;
    int  ticks_100ms = 0;
    static bool external_deleted = false;

    while (1) {
        // BUTTON1: Suspend/Resume StateDemo
        if (gpio_get_level(BUTTON1_PIN) == 0) {
            vTaskDelay(pdMS_TO_TICKS(50)); // debounce
            if (!suspended) {
                ESP_LOGW(TAG, "=== SUSPEND StateDemo ===");
                vTaskSuspend(state_demo_task_handle);
                leds_off();
                gpio_set_level(LED_SUSPENDED, 1);
                suspended = true;
            } else {
                ESP_LOGW(TAG, "=== RESUME StateDemo ===");
                vTaskResume(state_demo_task_handle);
                gpio_set_level(LED_SUSPENDED, 0);
                suspended = false;
            }
            while (gpio_get_level(BUTTON1_PIN) == 0) vTaskDelay(pdMS_TO_TICKS(10));
        }

        // BUTTON2: Give semaphore
        if (gpio_get_level(BUTTON2_PIN) == 0) {
            vTaskDelay(pdMS_TO_TICKS(50)); // debounce
            ESP_LOGW(TAG, "=== GIVE SEMAPHORE ===");
            xSemaphoreGive(demo_semaphore);
            while (gpio_get_level(BUTTON2_PIN) == 0) vTaskDelay(pdMS_TO_TICKS(10));
        }

        // ลบ external task หลัง ~15 วินาที
        if (!external_deleted && ticks_100ms >= 150) { // 150*100ms = 15s
            if (external_delete_handle) {
                ESP_LOGW(TAG, "Deleting external task now");
                vTaskDelete(external_delete_handle);
                external_deleted = true;
            }
        }

        ticks_100ms++;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* ================================
 * app_main
 * ================================ */
void app_main(void)
{
    ESP_LOGI(TAG, "=== FreeRTOS Task States — Step 2 (Advanced) ===");

    // LEDs
    gpio_config_t leds = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << LED_RUNNING) | (1ULL << LED_READY) |
                        (1ULL << LED_BLOCKED) | (1ULL << LED_SUSPENDED),
        .pull_down_en = 0,
        .pull_up_en   = 0,
    };
    gpio_config(&leds);
    leds_off();

    // BUTTON1 (GPIO0) — มี internal pull-up
    gpio_config_t btn1 = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BUTTON1_PIN),
        .pull_up_en = 1,
        .pull_down_en = 0,
    };
    gpio_config(&btn1);

    // BUTTON2 (GPIO35) — input-only, ไม่มี internal pull-up
    gpio_config_t btn2 = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BUTTON2_PIN),
        .pull_up_en = 0,   // ⭐ ต้องมีภายนอก หรือเปลี่ยนไปใช้พินที่มี pull-up ได้ (เช่น GPIO27)
        .pull_down_en = 0,
    };
    gpio_config(&btn2);

    // Binary semaphore
    demo_semaphore = xSemaphoreCreateBinary();
    if (!demo_semaphore) {
        ESP_LOGE(TAG, "Failed to create semaphore");
        return;
    }

    // Step1 tasks
    xTaskCreate(state_demo_task,       "StateDemo", 4096, NULL, 3, &state_demo_task_handle);
    xTaskCreate(ready_state_demo_task, "ReadyDemo", 2048, NULL, 3, &ready_state_demo_handle);
    xTaskCreate(control_task,          "Control",   3072, NULL, 4, &control_task_handle);

    // Step2 tasks
    static int self_delete_time = 10; // วินาที
    xTaskCreate(self_deleting_task,    "SelfDelete", 2048, &self_delete_time, 2, NULL);
    xTaskCreate(external_delete_task,  "ExtDelete",  2048, NULL,               2, &external_delete_handle);

    ESP_LOGI(TAG, "LED: 2=Running, 4=Ready, 5=Blocked, 18=Suspended");
    ESP_LOGI(TAG, "BTN: GPIO0=Susp/Resume, GPIO35=Give semaphore (need external pull-up)");
}
