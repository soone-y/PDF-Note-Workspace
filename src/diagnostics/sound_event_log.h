// file: diagnostics/sound_event_log.h
#pragma once

namespace sound_event_log {

// Starts or stops recording to sound_events.log so that it follows the runtime
// debug-log configuration (AppLogKind::Sound, off by default).  Call on the
// main UI thread after ApplyRuntimeLogConfigFromWorkspace.  While enabled it
// records, with the last input that ui::silent_input saw:
//   - edit-control warning beeps that ui::edit_beep_guard silenced (the
//     guard runs whether or not the log is enabled; the log only observes);
//   - Windows EVENT_SYSTEM_SOUND notifications for other system sounds.
// It never plays or changes a sound.  A failure leaves the app as is.
void SyncWithRuntimeConfig() noexcept;

} // namespace sound_event_log
