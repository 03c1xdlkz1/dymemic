#![windows_subsystem = "windows"]

use std::fs::{self, OpenOptions};
use std::io::Write;
use std::collections::HashSet;
use std::thread;
use std::time::{Duration, Instant};
use windows::core::{HSTRING, Result as WinResult};
use windows::UI::Notifications::NotificationKinds;
use windows::UI::Notifications::Management::{
    UserNotificationListener, UserNotificationListenerAccessStatus,
};
use windows::Win32::System::WinRT::{RoInitialize, RoUninitialize, RO_INIT_MULTITHREADED};

const PIPE_NAME: &str = r"\\.\pipe\DynamicIslandMessenger";
const POLL_INTERVAL: Duration = Duration::from_secs(2);
const NOTIFICATION_DISPLAY_TIME: Duration = Duration::from_secs(8);

struct NotificationRecord {
    id: u32,
    app: String,
    title: String,
    body: String,
    app_id: String,
}

fn log_line(message: &str) {
    let Some(local_app_data) = std::env::var_os("LOCALAPPDATA") else {
        return;
    };
    let directory = std::path::PathBuf::from(local_app_data).join("DynamicIslandMessenger");
    if fs::create_dir_all(&directory).is_err() {
        return;
    }
    if let Ok(mut file) = OpenOptions::new()
        .create(true)
        .append(true)
        .open(directory.join("companion.log"))
    {
        let _ = writeln!(file, "{message}");
    }
}

fn bounded_text(value: &str, max_bytes: usize) -> &str {
    let mut end = value.len().min(max_bytes);
    while !value.is_char_boundary(end) {
        end -= 1;
    }
    &value[..end]
}

fn field(value: &str, max_bytes: usize) -> String {
    let mut encoded = String::new();
    for byte in bounded_text(value, max_bytes).as_bytes() {
        if byte.is_ascii_alphanumeric() || matches!(*byte, b' ' | b'.' | b'-' | b'_' | b'(' | b')') {
            encoded.push(*byte as char);
        } else {
            use std::fmt::Write as _;
            let _ = write!(encoded, "%{byte:02X}");
        }
    }
    encoded
}

fn send_notification(app: &str, title: &str, body: &str, app_id: &str) -> bool {
    let line = format!(
        "{}\t{}\t{}\t{}\n",
        field(app, 256),
        field(title, 512),
        field(body, 4096),
        field(app_id, 512)
    );
    if line.len() > 32768 {
        log_line("Notification frame exceeded the named-pipe size limit.");
        return false;
    }
    match OpenOptions::new().write(true).open(PIPE_NAME) {
        Ok(mut pipe) => pipe.write_all(line.as_bytes()).is_ok(),
        Err(_) => false,
    }
}

fn read_notifications(
    listener: &UserNotificationListener,
) -> windows::core::Result<Vec<NotificationRecord>> {
    let notifications = listener.GetNotificationsAsync(NotificationKinds::Toast)?.get()?;
    let count = notifications.Size()?;
    let mut records = Vec::with_capacity(count as usize);
    for index in 0..count {
        let notification = notifications.GetAt(index)?;
        let mut record = NotificationRecord {
            id: notification.Id()?,
            app: String::new(),
            title: String::new(),
            body: String::new(),
            app_id: String::new(),
        };
        if let Ok(info) = notification.AppInfo() {
            if let Ok(display_info) = info.DisplayInfo() {
                if let Ok(name) = display_info.DisplayName() {
                    record.app = name.to_string_lossy();
                }
            }
            if let Ok(id) = info.AppUserModelId() {
                record.app_id = id.to_string_lossy();
            }
        }

        if let Ok(content) = notification.Notification() {
            if let Ok(visual) = content.Visual() {
                let binding_name = HSTRING::from("ToastGeneric");
                if let Ok(binding) = visual.GetBinding(&binding_name) {
                    if let Ok(elements) = binding.GetTextElements() {
                        let text_count = elements.Size()?;
                        for text_index in 0..text_count {
                            if let Ok(element) = elements.GetAt(text_index) {
                                if let Ok(text) = element.Text() {
                                    let text = text.to_string_lossy();
                                    if record.title.is_empty() {
                                        record.title = text;
                                    } else if !text.is_empty() {
                                        if !record.body.is_empty() {
                                            record.body.push(' ');
                                        }
                                        record.body.push_str(&text);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        records.push(record);
    }
    Ok(records)
}

fn run() -> windows::core::Result<()> {
    let _apartment = WinRtApartment::initialize()?;
    let listener = UserNotificationListener::Current()?;
    let access = listener.RequestAccessAsync()?.get()?;
    if access != UserNotificationListenerAccessStatus::Allowed {
        log_line(&format!("Notification access denied: {access:?}"));
        return Ok(());
    }

    log_line("Notification listener started.");
    let mut initialized = false;
    let mut seen_ids = HashSet::new();
    let mut active_until: Option<Instant> = None;
    let mut pipe_error_reported = false;
    let mut last_query_error_log = None;
    loop {
        match read_notifications(&listener) {
            Ok(records) if !initialized => {
                seen_ids.extend(records.iter().map(|record| record.id));
                initialized = true;
                log_line(&format!("Notification listener initialized with {} existing notifications.", records.len()));
            }
            Ok(records) => {
                let newest_unseen = records.iter().rev().find(|record| !seen_ids.contains(&record.id));
                if let Some(record) = newest_unseen {
                    if send_notification(&record.app, &record.title, &record.body, &record.app_id) {
                        seen_ids.extend(records.iter().map(|notification| notification.id));
                        active_until = Some(Instant::now() + NOTIFICATION_DISPLAY_TIME);
                        pipe_error_reported = false;
                    } else if !pipe_error_reported {
                        log_line("Windhawk notification pipe is unavailable; will retry when a new notification is pending.");
                        pipe_error_reported = true;
                    }
                }
                seen_ids.retain(|id| records.iter().any(|record| record.id == *id));
                if active_until.is_some_and(|deadline| Instant::now() >= deadline) {
                    if send_notification("", "", "", "") {
                        active_until = None;
                    } else if !pipe_error_reported {
                        log_line("Could not clear the displayed notification because the Windhawk pipe is unavailable.");
                        pipe_error_reported = true;
                    }
                }
            }
            Err(error) => {
                let should_log = last_query_error_log
                    .is_none_or(|last: Instant| last.elapsed() >= Duration::from_secs(30));
                if should_log {
                    log_line(&format!("Notification query failed: {error}"));
                    last_query_error_log = Some(Instant::now());
                }
            }
        }
        thread::sleep(POLL_INTERVAL);
    }
}

struct WinRtApartment;

impl WinRtApartment {
    fn initialize() -> WinResult<Self> {
        unsafe {
            RoInitialize(RO_INIT_MULTITHREADED)?;
        }
        Ok(Self)
    }
}

impl Drop for WinRtApartment {
    fn drop(&mut self) {
        unsafe {
            RoUninitialize();
        }
    }
}

fn main() {
    if let Err(error) = run() {
        log_line(&format!("Companion stopped: {error}"));
    }
}