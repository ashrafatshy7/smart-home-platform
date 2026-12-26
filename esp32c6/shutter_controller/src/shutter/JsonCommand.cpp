#include "JsonCommand.h"

#include <ArduinoJson.h>
#include <string.h>
#include <strings.h>

namespace sc {

bool parseJsonCommand(const char* json, JsonCommand& out) {
  memset(&out, 0, sizeof(out));
  JsonDocument doc;
  if (deserializeJson(doc, json) || !doc.is<JsonObject>()) return false;
  const char* id = doc["id"] | "";
  if (strlen(id) < sizeof(out.id)) memcpy(out.id, id, strlen(id) + 1);
  const char* action = doc["action"] | "";
  if (strcasecmp(action, "position") != 0) return parseAction(action, out.action);
  out.action = ShutterAction::SetPosition;
  out.position = doc["position"] | -1.0f;
  return out.position >= 0.0f && out.position <= 100.0f;
}

}  // namespace sc
