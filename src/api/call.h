// Shared by the JSON command and query translators.
#pragma once

#include "base/json.h"
#include "engine/session.h"

void write_def(jw *w, const session *s, const char *key, def_id d); // omitted when 0
void write_point(jw *w, const char *key, dnd_point p);
void write_cells(jw *w, const dnd_run *runs, u32 n); // "cells": the ground that something covers
bool point_param(const json *v, dnd_point *p);
// Heights that were left out: the ground, or for somebody who moves the height at which it already is.
void fill_level(session *s, const ent *who, bool moves, dnd_point *p);
void ids_of_mask(jw *w, const session *s, const char *key, const def_id *table, u64 mask);
void write_target_spec(jw *w, const action_def *a);

extern const char *const SIZES[];
extern const char *const MODES[];
extern const char *const SLOT_NAMES[];
extern const char *const COSTS[];
extern const char *const RARITIES[];

// Refuses a request because of one of its parameters.
[[nodiscard]] status refuse_param(session *s, sv name, const char *reason);
// Compares a request with the description of the interface: names, types and completeness of its parameters.
[[nodiscard]] status check_request(session *s, const json *req, sv op);
// Handles the read-only operations; members are added to the open response object.
[[nodiscard]] status run_query(session *s, const json *req, sv op, jw *w);
[[nodiscard]] status query_definition(session *s, const json *req, jw *w);  // one definition in full
[[nodiscard]] status query_definitions(session *s, const json *req, jw *w); // all of a kind
[[nodiscard]] status query_schema(session *s, jw *w);                       // the interface itself
void write_event_schema(jw *w);
