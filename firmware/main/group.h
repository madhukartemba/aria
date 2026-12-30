#pragma once

#include "sdkconfig.h"

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

// Plays what this speaker plays on other Arias too, in time (docs/sync.md). The members are
// kept in NVS by their fixed ID, so they are found again under a new IP address.

#define GROUP_MAX CONFIG_ARIA_GROUP_MAX   // besides this speaker
#define GROUP_JSON_SIZE (128 + 228 * GROUP_MAX)

esp_err_t group_start(void);
// `list`: the members' IP addresses, separated by spaces, commas or line breaks; empty ends
// the group. On an error `err` says why, for people, and nothing changes.
esp_err_t group_set(const char *list, char *err, size_t err_size);
int group_count(void);
// Measured: from the moment at which sound comes from the source until it is heard, on all speakers of the group.
// Without the converters, and a computer's own buffer. 0 = nothing plays for a group.
float group_delay_ms(void);
// Line-in straight to the others instead of over the router, if all of them hear it (docs/link.md). Kept in NVS.
// It is the group's: those that play along take it over from the leader, for when one of them leads.
esp_err_t group_set_low_delay(bool on);
// {"id":"...","max":4,"low":the setting,"direct":it is in use,
//  "volume":of the group,"muted",
//  "members":[{"address","id","state","error_us","buffered_ms","recovered","lost","direct":it hears us,"volume":-1 = has none}]}
void group_json(char *out, size_t n);

// The volume of the whole group, for whatever sets that of the music: AirPlay, DLNA, a computer on USB, the touch
// points. It is that of the loudest; the differences between the speakers stay, also after they were all at one end.
// A speaker that plays something of its own is left alone. Without a group, or on a speaker that only plays along, it
// is this speaker's volume.
#if CONFIG_ARIA_SYNC
int group_get_volume(void);
void group_set_volume(int volume);
void group_set_mute(bool mute);
#else
#include "audio.h"
static inline int group_get_volume(void) { return audio_get_volume(); }
static inline void group_set_volume(int volume) { audio_set_volume(volume, true); }
static inline void group_set_mute(bool mute) { audio_set_mute(mute); }
#endif
