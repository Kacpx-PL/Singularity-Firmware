#include "http_service.h"
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <memory>
#include <vector>
#include <new>

namespace {

struct HttpRequestContext {
    std::unique_ptr<HTTPClient> client;
    std::unique_ptr<WiFiClientSecure> secure_client;
    std::unique_ptr<WiFiClient> plain_client;

    ~HttpRequestContext() {
        if (client) {
            client->end();
        }
    }
};

struct AsyncHttpRequest {
    std::string url;
    int timeout_ms;
};

enum class AsyncHttpState : uint8_t {
    Idle,
    Running,
    Complete,
};

SemaphoreHandle_t g_async_mutex = nullptr;
AsyncHttpState g_async_state = AsyncHttpState::Idle;
HttpResponse g_async_response;
bool g_discard_async_response = false;

bool ensure_async_mutex() {
    if (!g_async_mutex) {
        g_async_mutex = xSemaphoreCreateMutex();
    }
    return g_async_mutex != nullptr;
}

void lock_async_state() {
    xSemaphoreTake(g_async_mutex, portMAX_DELAY);
}

void unlock_async_state() {
    xSemaphoreGive(g_async_mutex);
}

HttpResponse perform_http_fetch(const char* url, int timeout_ms) {
    HttpResponse response;

    if (!url || !*url) {
        response.error = "empty url";
        return response;
    }

    if (WiFi.status() != WL_CONNECTED) {
        response.error = "wifi not connected";
        return response;
    }

    const bool use_https = (strncasecmp(url, "https://", 8) == 0);
    const bool use_http = (strncasecmp(url, "http://", 7) == 0);
    if (!use_http && !use_https) {
        response.error = "unsupported url scheme";
        return response;
    }

    HttpRequestContext context;
    context.client.reset(new (std::nothrow) HTTPClient());
    if (!context.client) {
        response.error = "out of memory";
        return response;
    }

    context.client->setTimeout(timeout_ms);
    context.client->setConnectTimeout(timeout_ms);
    context.client->setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);

    bool begin_ok = false;
    if (use_https) {
        context.secure_client.reset(new (std::nothrow) WiFiClientSecure());
        if (!context.secure_client) {
            response.error = "out of memory";
            return response;
        }
        context.secure_client->setInsecure();
        begin_ok = context.client->begin(*context.secure_client, url);
    } else {
        context.plain_client.reset(new (std::nothrow) WiFiClient());
        if (!context.plain_client) {
            response.error = "out of memory";
            return response;
        }
        begin_ok = context.client->begin(*context.plain_client, url);
    }

    if (!begin_ok) {
        response.error = "http begin failed";
        return response;
    }

    const int http_code = context.client->GET();
    response.status_code = http_code;
    response.ok = (http_code >= 200 && http_code < 300);

    if (response.ok) {
        response.body = context.client->getString().c_str();
    } else {
        response.error = context.client->errorToString(http_code).c_str();
    }

    return response;
}

void async_http_worker(void* arg) {
    std::unique_ptr<AsyncHttpRequest> request(static_cast<AsyncHttpRequest*>(arg));
    HttpResponse response = perform_http_fetch(request->url.c_str(), request->timeout_ms);

    lock_async_state();
    if (g_discard_async_response) {
        g_async_response = HttpResponse{};
        g_async_state = AsyncHttpState::Idle;
        g_discard_async_response = false;
    } else {
        g_async_response = std::move(response);
        g_async_state = AsyncHttpState::Complete;
    }
    unlock_async_state();
    vTaskDelete(nullptr);
}

}  // namespace

HttpResponse http_fetch(const char* url, int timeout_ms) {
    return perform_http_fetch(url, timeout_ms);
}

bool http_fetch_start(const char* url, int timeout_ms, const char** err) {
    if (err) {
        *err = nullptr;
    }
    if (!url || !*url) {
        if (err) *err = "empty url";
        return false;
    }
    if (!ensure_async_mutex()) {
        if (err) *err = "could not create HTTP request mutex";
        return false;
    }

    AsyncHttpRequest* request = new (std::nothrow) AsyncHttpRequest{url, timeout_ms};
    if (!request) {
        if (err) *err = "out of memory";
        return false;
    }

    lock_async_state();
    if (g_async_state != AsyncHttpState::Idle) {
        unlock_async_state();
        delete request;
        if (err) *err = "HTTP request already active or result unread";
        return false;
    }
    g_async_state = AsyncHttpState::Running;
    g_discard_async_response = false;
    unlock_async_state();

    const BaseType_t created = xTaskCreate(async_http_worker, "http_fetch", 12288,
                                           request, 1, nullptr);
    if (created != pdPASS) {
        lock_async_state();
        g_async_state = AsyncHttpState::Idle;
        unlock_async_state();
        delete request;
        if (err) *err = "could not create HTTP worker task";
        return false;
    }
    return true;
}

const char* http_fetch_status() {
    if (!g_async_mutex) {
        return "idle";
    }
    lock_async_state();
    const char* status = "idle";
    if (g_async_state == AsyncHttpState::Running) {
        status = "running";
    } else if (g_async_state == AsyncHttpState::Complete) {
        status = "complete";
    }
    unlock_async_state();
    return status;
}

bool http_fetch_result(HttpResponse& response, const char** err) {
    if (err) {
        *err = nullptr;
    }
    if (!ensure_async_mutex()) {
        if (err) *err = "HTTP request result is not ready";
        return false;
    }
    lock_async_state();
    if (g_async_state != AsyncHttpState::Complete) {
        unlock_async_state();
        if (err) *err = "HTTP request result is not ready";
        return false;
    }
    response = std::move(g_async_response);
    g_async_response = HttpResponse{};
    g_async_state = AsyncHttpState::Idle;
    unlock_async_state();
    return true;
}

void http_cleanup() {
    if (!g_async_mutex) {
        return;
    }
    lock_async_state();
    if (g_async_state == AsyncHttpState::Complete) {
        g_async_response = HttpResponse{};
        g_async_state = AsyncHttpState::Idle;
    } else if (g_async_state == AsyncHttpState::Running) {
        g_discard_async_response = true;
    }
    unlock_async_state();
}
