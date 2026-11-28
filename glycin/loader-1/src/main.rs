//! Загрузчик glycin для Paint.NET, протокол "1+" (glycin 1.x-2.x).
//! glycin запускает программу в песочнице (bubblewrap + seccomp), передаёт файл через сокет,
//! а пиксели забирает через общую память.

#[path = "../../common/decode.rs"]
mod decode;

use std::io::Read;
use std::sync::Mutex;

use glycin_utils::*;

struct PdnLoader {
    image: Mutex<Option<decode::Decoded>>,
}

fn err_from(msg: String, internal: bool) -> LoaderError {
    let r = Err::<(), _>(std::io::Error::new(std::io::ErrorKind::InvalidData, msg));
    if internal { r.internal_error().unwrap_err() } else { r.loading_error().unwrap_err() }
}

impl LoaderImplementation for PdnLoader {
    fn init(
        &self,
        mut stream: UnixStream,
        _mime_type: String,
        _details: InitializationDetails,
    ) -> Result<ImageInfo, LoaderError> {
        decode::init_locale();
        let mut data = Vec::new();
        stream.read_to_end(&mut data).internal_error()?;
        let img = decode::decode(&data).map_err(|m| err_from(m, false))?;

        let mut info = ImageInfo::new(img.width, img.height);
        info.details.format_name = Some(String::from("Paint.NET"));
        info.details.dimensions_inch = img.inches;
        *self.image.lock().map_err(|e| err_from(e.to_string(), true))? = Some(img);
        Ok(info)
    }

    fn frame(&self, _frame_request: FrameRequest) -> Result<Frame, LoaderError> {
        let guard = self.image.lock().map_err(|e| err_from(e.to_string(), true))?;
        let img = guard.as_ref().loading_error()?;
        let format = if img.has_alpha { MemoryFormat::R8g8b8a8 } else { MemoryFormat::R8g8b8 };
        let mut memory = SharedMemory::new(img.pixels.len() as u64);
        memory.copy_from_slice(&img.pixels);
        let mut frame = Frame::new(img.width, img.height, format, memory.into_binary_data())?;
        frame.details.bit_depth = Some(8);
        frame.details.alpha_channel = Some(img.has_alpha);
        Ok(frame)
    }
}

init_main!(PdnLoader { image: Mutex::new(None) });
