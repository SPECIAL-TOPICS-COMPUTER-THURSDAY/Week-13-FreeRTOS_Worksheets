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
#define LED_RUNNING    GPIO_NUM_2
#define LED_READY      GPIO_NUM_4
#define LED_BLOCKED    GPIO_NUM_5
#define LED_SUSPENDED  GPIO_NUM_18

#define BUTTON1_PIN    GPIO_NUM_0    // Suspend/Resume (มี internal pull-up)
#define BUTTON2_PIN    GPIO_NUM_35   // Give semaphore (input-only, ไม่มี internal pull-up)

static const char *TAG = "EX1_STATE_COUNTER";

// ===== Handles =====
static TaskHandle_t state_demo_task_handle   = NULL;
static TaskHandle_t ready_state_demo_handle  = NULL;
static TaskHandle_t control_task_handle      = NULL;
static TaskHandle_t external_delete_handle   = NULL;

// ===== Sync =====
static SemaphoreHandle_t demo_semaphore = NULL;

// ===== State names =====
static const char* state_names[] = {
    "Running","Ready","Blocked","Suspended","Deleted","Invalid"
};
static inline const char* get_state_name(eTaskState s){
    return (s <= eDeleted) ? state_names[s] : state_names[5];
}

// ===== Helpers =====
static inline void leds_off(void){
    gpio_set_level(LED_RUNNING,   0);
    gpio_set_level(LED_READY,     0);
    gpio_set_level(LED_BLOCKED,   0);
    gpio_set_level(LED_SUSPENDED, 0);
}

// ====== Exercise 1: Counter ======
volatile uint32_t state_changes[5] = {0};

static void count_state_change(eTaskState old_state, eTaskState new_state)
{
    if (old_state != new_state && new_state <= eDeleted) {
        state_changes[new_state]++;
        ESP_LOGI(TAG, "State change: %s -> %s (Count[%s]=%" PRIu32 ")",
                 get_state_name(old_state), get_state_name(new_state),
                 get_state_name(new_state), state_changes[new_state]);
    }
}

/* ================================
 * Step 1 tasks (Basic states)
 * ================================ */
static void state_demo_task(void *pv)
{
    ESP_LOGI(TAG, "State Demo Task started (prio=3)");
    int cycle = 0;
    eTaskState cur = eReady; // assume started then scheduled to Running
    count_state_change(cur, eRunning); cur = eRunning;

    while (1) {
        cycle++;
        ESP_LOGI(TAG, "=== Cycle %d ===", cycle);

        // RUNNING: heavy work
        leds_off(); gpio_set_level(LED_RUNNING, 1);
        for (int i = 0; i < 1000000; i++) {
            volatile int d = i * 2; (void)d;
            if ((i & 0x3FFFF) == 0) taskYIELD();
        }

        // READY: yield ให้ task prio เท่ากัน
        leds_off(); gpio_set_level(LED_READY, 1);
        count_state_change(cur, eReady); cur = eReady;
        taskYIELD();
        // กลับมา RUNNING
        leds_off(); gpio_set_level(LED_RUNNING, 1);
        count_state_change(cur, eRunning); cur = eRunning;

        // BLOCKED: รอ semaphore
        leds_off(); gpio_set_level(LED_BLOCKED, 1);
        count_state_change(cur, eBlocked); cur = eBlocked;
        if (xSemaphoreTake(demo_semaphore, pdMS_TO_TICKS(2000)) == pdTRUE) {
            // ได้ semaphore -> RUNNING ชั่วครู่
            leds_off(); gpio_set_level(LED_RUNNING, 1);
            count_state_change(cur, eRunning); cur = eRunning;
            // หน่วงสั้นๆ
            leds_off(); gpio_set_level(LED_BLOCKED, 1);
            count_state_change(cur, eBlocked); cur = eBlocked;
            vTaskDelay(pdMS_TO_TICKS(500));
            leds_off(); gpio_set_level(LED_RUNNING, 1);
            count_state_change(cur, eRunning); cur = eRunning;
        } else {
            leds_off(); // timeout แล้วไปต่อ
        }

        // BLOCKED: vTaskDelay
        gpio_set_level(LED_BLOCKED, 1);
        count_state_change(cur, eBlocked); cur = eBlocked;
        vTaskDelay(pdMS_TO_TICKS(1000));
        // ตื่นขึ้นมา → Ready → แล้ววิ่งเป็น Running (ในเดโมเราถือว่าเข้ารันทันที)
        leds_off(); gpio_set_level(LED_RUNNING, 1);
        count_state_change(cur, eRunning); cur = eRunning;
    }
}

static void ready_state_demo_task(void *pv)
{
    ESP_LOGI(TAG, "Ready State Demo started (prio=3)");
    while (1) {
        for (int i = 0; i < 100000; i++) { volatile int d = i; (void)d; }
        vTaskDelay(pdMS_TO_TICKS(150));
    }
}

/* =======================================
 * Self-deleting & External-delete (จาก Step 2)
 * ======================================= */
static void self_deleting_task(void *pv)
{
    int *lt = (int*)pv;
    int t = lt ? *lt : 10;
    ESP_LOGI(TAG, "Self-delete lifetime = %d s", t);
    for (int i = t; i > 0; --i) {
        ESP_LOGI(TAG, "Self-delete countdown: %d", i);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    count_state_change(eRunning, eDeleted);
    ESP_LOGI(TAG, "Self-delete -> DELETED");
    vTaskDelete(NULL);
}

static void external_delete_task(void *pv)
{
    int c = 0;
    ESP_LOGI(TAG, "External-delete task started (prio=2)");
    while (1) {
        ESP_LOGI(TAG, "ExtDelete running: %d", c++);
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
        // Suspend/Resume StateDemo
        if (gpio_get_level(BUTTON1_PIN) == 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
            if (!suspended) {
                eTaskState before = eTaskGetState(state_demo_task_handle);
                count_state_change(before, eSuspended);
                vTaskSuspend(state_demo_task_handle);
                leds_off(); gpio_set_level(LED_SUSPENDED, 1);
                suspended = true;
                ESP_LOGW(TAG, "=== SUSPEND StateDemo ===");
            } else {
                count_state_change(eSuspended, eReady);
                vTaskResume(state_demo_task_handle);
                leds_off(); gpio_set_level(LED_READY, 1); // ชั่วครู่ก่อนถูกจัดคิว
                suspended = false;
                ESP_LOGW(TAG, "=== RESUME StateDemo ===");
            }
            while (gpio_get_level(BUTTON1_PIN) == 0) vTaskDelay(pdMS_TO_TICKS(10));
        }

        // Give semaphore
        if (gpio_get_level(BUTTON2_PIN) == 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
            ESP_LOGW(TAG, "=== GIVE SEMAPHORE ===");
            xSemaphoreGive(demo_semaphore);
            while (gpio_get_level(BUTTON2_PIN) == 0) vTaskDelay(pdMS_TO_TICKS(10));
        }

        // Delete external task after ~15s
        if (!external_deleted && ticks_100ms >= 150) {
            if (external_delete_handle) {
                ESP_LOGW(TAG, "Deleting external task");
                count_state_change(eRunning, eDeleted);
                vTaskDelete(external_delete_handle);
                external_deleted = true;
            }
        }

        // รายงานสรุป counter ทุก ~5s
        if (ticks_100ms % 50 == 0) {
            ESP_LOGI(TAG, "COUNTS — Run:%" PRIu32 " Ready:%" PRIu32 " Block:%" PRIu32 " Susp:%" PRIu32 " Del:%" PRIu32,
                     state_changes[eRunning], state_changes[eReady], state_changes[eBlocked],
                     state_changes[eSuspended], state_changes[eDeleted]);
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
    ESP_LOGI(TAG, "=== Exercise 1: State Transition Counter ===");

    // LEDs
    gpio_config_t leds = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << LED_RUNNING) | (1ULL << LED_READY) |
                        (1ULL << LED_BLOCKED) | (1ULL << LED_SUSPENDED),
        .pull_down_en = 0, .pull_up_en = 0,
    };
    gpio_config(&leds);
    leds_off();

    // BUTTON1 (GPIO0) — pull-up ภายใน
    gpio_config_t btn1 = {
        .intr_type = GPIO_INTR_DISABLE, .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BUTTON1_PIN), .pull_up_en = 1, .pull_down_en = 0,
    };
    gpio_config(&btn1);

    // BUTTON2 (GPIO35) — input-only, ไม่มี pull-up ภายใน
    gpio_config_t btn2 = {
        .intr_type = GPIO_INTR_DISABLE, .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BUTTON2_PIN), .pull_up_en = 0, .pull_down_en = 0,
    };
    gpio_config(&btn2);

    // Binary semaphore
    demo_semaphore = xSemaphoreCreateBinary();
    if (!demo_semaphore) { ESP_LOGE(TAG, "semaphore create failed"); return; }

    // Tasks
    xTaskCreate(state_demo_task,       "StateDemo", 4096, NULL, 3, &state_demo_task_handle);
    xTaskCreate(ready_state_demo_task, "ReadyDemo", 2048, NULL, 3, &ready_state_demo_handle);
    xTaskCreate(control_task,          "Control",   3072, NULL, 4, &control_task_handle);

    static int self_delete_time = 10; // วินาที
    xTaskCreate(self_deleting_task,    "SelfDelete", 2048, &self_delete_time, 2, NULL);
    xTaskCreate(external_delete_task,  "ExtDelete",  2048, NULL,               2, &external_delete_handle);

    ESP_LOGI(TAG, "LED: 2=Running, 4=Ready, 5=Blocked, 18=Suspended");
    ESP_LOGI(TAG, "BTN: GPIO0=Susp/Resume, GPIO35=Semaphore (need external pull-up)");
}
