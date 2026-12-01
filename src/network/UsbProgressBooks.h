#pragma once

#include <ArduinoJson.h>

// CrossInk's paged "books" and "extras_books" queries. Only one cursor is live per USB session.
namespace usbserial {
const char* listProgressBooks(JsonObjectConst request, JsonDocument& response, bool extras);
void expireProgressBooks(bool home);
void resetProgressBooks();
}  // namespace usbserial
