#![windows_subsystem = "windows"]

use std::fs::{self, OpenOptions};
use std::io::Write;
use std::thread;
use std::time::Duration;
use windows::core::{HSTRING, Result as WinResult};
use windows::UI::Notifications::NotificationKinds;
use windows::UI::Notifications::Management::{
    UserNotificationListener, UserNotificationListenerAccessStatus,
};
use windows::Win32::System::WinRT::{RoInitialize, RoUninitialize, RO_INIT_MULTITHREADED};

const PIPE_NAME: &str = r"\\.\pipe\DynamicIslandMessenger";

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

fn field(value: &str) -> String {
    let mut encoded = String::new();
    for byte in value.as_bytes() {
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
        field(app),
        field(title),
        field(body),
        field(app_id)
    );
    match OpenOptions::new().write(true).open(PIPE_NAME) {
        Ok(mut pipe) => pipe.write_all(line.as_bytes()).is_ok(),
        Err(_) => false,
    }
}

fn latest_notification(
    listener: &UserNotificationListener,
) -> windows::core::Result<Option<(String, String, String, String)>> {
    let notifications = listener.GetNotificationsAsync(NotificationKinds::Toast)?.get()?;
    let count = notifications.Size()?;
    if count == 0 {
        return Ok(None);
    }

    let notification = notifications.GetAt(count - 1)?;
    let mut app = String::new();
    let mut app_id = String::new();
    if let Ok(info) = notification.AppInfo() {
        if let Ok(display_info) = info.DisplayInfo() {
            if let Ok(name) = display_info.DisplayName() {
                app = name.to_string_lossy();
            }
        }
        if let Ok(id) = info.AppUserModelId() {
            app_id = id.to_string_lossy();
        }
    }

    let mut title = String::new();
    let mut body = String::new();
    if let Ok(content) = notification.Notification() {
        if let Ok(visual) = content.Visual() {
            let binding_name = HSTRING::from("ToastGeneric");
            if let Ok(binding) = visual.GetBinding(&binding_name) {
                if let Ok(elements) = binding.GetTextElements() {
                    if let Ok(count) = elements.Size() {
                        for index in 0..count {
                            if let Ok(element) = elements.GetAt(index) {
                                if let Ok(text) = element.Text() {
                                    let text = text.to_string_lossy();
                                    if title.is_empty() {
                                        title = text;
                                    } else if !text.is_empty() {
                                        if !body.is_empty() {
                                            body.push(' ');
                                        }
                                        body.push_str(&text);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    Ok(Some((app, title, body, app_id)))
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
    let mut last_payload: Option<(String, String, String, String)> = None;
    loop {
        match latest_notification(&listener) {
            Ok(payload) if payload != last_payload => {
                let delivered = match &payload {
                    Some((app, title, body, app_id)) => {
                        send_notification(app, title, body, app_id)
                    }
                    None => send_notification("", "", "", ""),
                };
                if delivered {
                    last_payload = payload;
                }
            }
            Ok(_) => {}
            Err(error) => log_line(&format!("Notification query failed: {error}")),
        }
        thread::sleep(Duration::from_secs(2));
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