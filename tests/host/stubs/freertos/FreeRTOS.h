// Host-test stub: the critical-section macros are no-ops on a host.
#pragma once

struct portMUX_TYPE_stub {};
using portMUX_TYPE = portMUX_TYPE_stub;
#define portMUX_INITIALIZER_UNLOCKED {}
#define portENTER_CRITICAL(m) ((void) (m))
#define portEXIT_CRITICAL(m) ((void) (m))
