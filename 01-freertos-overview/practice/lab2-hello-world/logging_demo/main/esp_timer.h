void performance_demo(void)
{
    ESP_LOGI(TAG, "=== Performance Monitoring ===");
    
    // Measure execution time
    uint64_t start_time = esp_timer_get_time();
    
    // Simulate some work
    for (int i = 0; i < 1000000; i++) {
        volatile int dummy = i * 2;
    }
    
    uint64_t end_time = esp_timer_get_time();
    uint64_t execution_time = end_time - start_time;
    
    ESP_LOGI(TAG, "Execution time: %lld microseconds", execution_time);
    ESP_LOGI(TAG, "Execution time: %.2f milliseconds", execution_time / 1000.0);
}
```

### Exercise 3: Error Handling Demo

```c
void error_handling_demo(void)
{
    ESP_LOGI(TAG, "=== Error Handling Demo ===");
    
    // Simulate various error conditions
    esp_err_t result;
    
    // Success case
    result = ESP_OK;
    if (result == ESP_OK) {
        ESP_LOGI(TAG, "Operation completed successfully");
    }
    
    // Error cases
    result = ESP_ERR_NO_MEM;
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Error: %s", esp_err_to_name(result));
    }
    
    result = ESP_ERR_INVALID_ARG;
    ESP_ERROR_CHECK_WITHOUT_ABORT(result);
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "Non-fatal error: %s", esp_err_to_name(result));
    }
}