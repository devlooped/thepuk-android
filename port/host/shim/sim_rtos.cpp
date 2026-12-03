// FreeRTOS subset on std::thread: detached tasks, bounded queues, binary semaphores.
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "freertos/FreeRTOS.h"

struct sim_task {
    std::string name;
    std::mutex mu;
    std::condition_variable cv;
    uint32_t notify = 0;
};

struct sim_queue {
    std::mutex mu;
    std::condition_variable can_send, can_recv;
    size_t cap, item;
    std::deque<std::vector<uint8_t>> items;
};

namespace {
thread_local TaskHandle_t t_current = nullptr;
struct task_exit {};

template <class Pred>
bool wait_until(std::condition_variable& cv, std::unique_lock<std::mutex>& lk, TickType_t ticks, Pred pred) {
    if (ticks == portMAX_DELAY) {
        cv.wait(lk, pred);
        return true;
    }
    return cv.wait_for(lk, std::chrono::milliseconds(ticks), pred);
}
}  // namespace

extern "C" {

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, uint32_t, void* arg, UBaseType_t, TaskHandle_t* out,
                                   BaseType_t) {
    sim_task* t = new sim_task{};
    t->name = name ? name : "task";
    if (out) *out = t;
    std::thread([t, fn, arg] {
        t_current = t;
        try {
            fn(arg);
        } catch (const task_exit&) {
        }
    }).detach();
    return pdPASS;
}

// Only self-deletion (nullptr / own handle) is supported.
void vTaskDelete(TaskHandle_t t) {
    if (!t || t == t_current) throw task_exit{};
}

void vTaskDelay(TickType_t ticks) { std::this_thread::sleep_for(std::chrono::milliseconds(ticks ? ticks : 1)); }

TickType_t xTaskGetTickCount(void) {
    static const auto t0 = std::chrono::steady_clock::now();
    return (TickType_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

TaskHandle_t xTaskGetCurrentTaskHandle(void) { return t_current; }

uint32_t ulTaskNotifyTake(BaseType_t xClearCountOnExit, TickType_t xTicksToWait) {
    sim_task* t = t_current;
    if (!t) {
        if (xTicksToWait && xTicksToWait != portMAX_DELAY)
            std::this_thread::sleep_for(std::chrono::milliseconds(xTicksToWait));
        return 0;
    }
    std::unique_lock<std::mutex> lk(t->mu);
    if (!wait_until(t->cv, lk, xTicksToWait, [t] { return t->notify > 0; })) return 0;
    const uint32_t prev = t->notify;
    t->notify = xClearCountOnExit ? 0 : prev - 1;
    return prev;
}

BaseType_t xTaskNotifyGive(TaskHandle_t xTaskToNotify) {
    if (!xTaskToNotify) return pdFALSE;
    std::lock_guard<std::mutex> lk(xTaskToNotify->mu);
    xTaskToNotify->notify++;
    xTaskToNotify->cv.notify_one();
    return pdPASS;
}

QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t item_size) {
    sim_queue* q = new sim_queue;
    q->cap = len;
    q->item = item_size;
    return q;
}

BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t wait) {
    std::unique_lock<std::mutex> lk(q->mu);
    if (!wait_until(q->can_send, lk, wait, [q] { return q->items.size() < q->cap; })) return pdFALSE;
    std::vector<uint8_t> v(q->item);
    if (q->item && item) memcpy(v.data(), item, q->item);
    q->items.push_back(std::move(v));
    q->can_recv.notify_one();
    return pdTRUE;
}

BaseType_t xQueueSendToFront(QueueHandle_t q, const void* item, TickType_t wait) {
    std::unique_lock<std::mutex> lk(q->mu);
    if (!wait_until(q->can_send, lk, wait, [q] { return q->items.size() < q->cap; })) return pdFALSE;
    std::vector<uint8_t> v(q->item);
    if (q->item && item) memcpy(v.data(), item, q->item);
    q->items.push_front(std::move(v));
    q->can_recv.notify_one();
    return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t q, void* item, TickType_t wait) {
    std::unique_lock<std::mutex> lk(q->mu);
    if (!wait_until(q->can_recv, lk, wait, [q] { return !q->items.empty(); })) return pdFALSE;
    if (q->item && item) memcpy(item, q->items.front().data(), q->item);
    q->items.pop_front();
    q->can_send.notify_one();
    return pdTRUE;
}

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) {
    std::lock_guard<std::mutex> lk(q->mu);
    return (UBaseType_t)q->items.size();
}

void vQueueDelete(QueueHandle_t q) { delete q; }

}  // extern "C"
