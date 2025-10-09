#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "FREERTOS_EXAMPLE";

// Task function prototype
void task_example(void *parameter);

void app_main(void)
{
    ESP_LOGI(TAG, "Starting FreeRTOS example");
    
    // Create a task
    xTaskCreate(
        task_example,           // Function to implement the task
        "task_example",         // Name of the task
        2048,                   // Stack size in words
        NULL,                   // Task input parameter
        5,                      // Priority of the task
        NULL                    // Task handle
    );
    
    ESP_LOGI(TAG, "Task created successfully");
}

void task_example(void *parameter)
{
    int counter = 0;
    
    while (1) {
        ESP_LOGI(TAG, "Task running, counter: %d", counter++);
        
        // Delay for 1 second
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}