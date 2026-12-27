// Shared by the JSON command and query translators.
#pragma once

#include "base/json.h"
#include "engine/session.h"

void write_def(jw *w, const session *s, const char *key, def_id d); // omitted when 0
void write_point(jw *w, const char *key, dnd_point p);
// Handles the read-only operations; members are added to the open response object.
[[nodiscard]] status run_query(session *s, const json *req, sv op, jw *w);
