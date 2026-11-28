//! Вызов общего декодера src/pdn.c из загрузчиков glycin.
use std::ffi::CStr;
use std::os::raw::{c_char, c_int};

/// Зеркало `PdnImage` из src/pdn.h.
#[repr(C)]
struct PdnImage {
    width: u32,
    height: u32,
    n_layers: c_int,
    has_alpha: c_int,
    rgba: *mut u8,
    dpi_x: f64,
    dpi_y: f64,
}

extern "C" {
    fn pdn_decode(data: *const u8, size: usize, out: *mut PdnImage, err: *mut c_char, errlen: usize) -> c_int;
    fn pdn_image_free(img: *mut PdnImage);
}

/// Сведённая картинка: RGBA (если есть прозрачность) или RGB, строки подряд.
pub struct Decoded {
    pub width: u32,
    pub height: u32,
    pub has_alpha: bool,
    pub pixels: Vec<u8>,
    /// Размер в дюймах, если в файле указано разрешение.
    #[allow(dead_code)]
    pub inches: Option<(f64, f64)>,
    /// Разрешение в точках на дюйм, если указано.
    #[allow(dead_code)]
    pub dpi: Option<(f64, f64)>,
}

/// Язык сообщений об ошибках. В песочнице glycin окружение очищено (--clearenv),
/// поэтому там всегда английский, как и у штатных загрузчиков glycin.
pub fn init_locale() {
    unsafe { libc::setlocale(libc::LC_ALL, b"\0".as_ptr() as *const c_char) };
}

/// Сводит все видимые слои. Ошибка - текст для пользователя.
pub fn decode(data: &[u8]) -> Result<Decoded, String> {
    let mut img = PdnImage {
        width: 0, height: 0, n_layers: 0, has_alpha: 0,
        rgba: std::ptr::null_mut(), dpi_x: 0.0, dpi_y: 0.0,
    };
    let mut err = [0 as c_char; 256];
    let st = unsafe { pdn_decode(data.as_ptr(), data.len(), &mut img, err.as_mut_ptr(), err.len()) };
    if st != 0 {
        let msg = unsafe { CStr::from_ptr(err.as_ptr()) }.to_string_lossy().into_owned();
        return Err(format!("Paint.NET: {msg}"));
    }
    let n = (img.width as usize) * (img.height as usize);
    let rgba = unsafe { std::slice::from_raw_parts(img.rgba, n * 4) };
    let has_alpha = img.has_alpha != 0;
    let pixels = if has_alpha {
        rgba.to_vec()
    } else {
        // без прозрачности отдаём RGB: на четверть меньше памяти
        let mut v = Vec::with_capacity(n * 3);
        for px in rgba.chunks_exact(4) {
            v.extend_from_slice(&px[..3]);
        }
        v
    };
    let inches = if img.dpi_x > 0.0 && img.dpi_y > 0.0 {
        Some((img.width as f64 / img.dpi_x, img.height as f64 / img.dpi_y))
    } else {
        None
    };
    let dpi = if img.dpi_x > 0.0 && img.dpi_y > 0.0 { Some((img.dpi_x, img.dpi_y)) } else { None };
    let out = Decoded { width: img.width, height: img.height, has_alpha, pixels, inches, dpi };
    unsafe { pdn_image_free(&mut img) };
    Ok(out)
}
