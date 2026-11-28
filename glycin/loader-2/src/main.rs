//! Загрузчик glycin для Paint.NET, протокол "2+" (glycin 3.x и новее).

#[path = "../../common/decode.rs"]
mod decode;

use std::io::Read;

use glycin_utils::*;
use gufo_common::physical_dimension::{PhysicalDimensionUnit, PixelDensity, PixelsPerPhysicalDimension};

struct PdnLoader {
    image: decode::Decoded,
}

fn expected(msg: String) -> ProcessError {
    Err::<(), _>(std::io::Error::new(std::io::ErrorKind::InvalidData, msg)).expected_error().unwrap_err()
}

impl LoaderImplementation for PdnLoader {
    fn load<B: ByteData, R: Read + Send + 'static>(
        mut stream: R,
        _mime_type: String,
        _details: InitializationDetails,
    ) -> Result<(Self, ImageDetails<B>), ProcessError> {
        decode::init_locale();
        let mut data = Vec::new();
        stream.read_to_end(&mut data).internal_error()?;
        let image = decode::decode(&data).map_err(expected)?;

        let mut details = ImageDetails::new(image.width, image.height);
        details.info_format_name = Some(String::from("Paint.NET"));
        Ok((PdnLoader { image }, details))
    }

    fn specific_frame<T: ByteData>(&mut self, _frame_request: FrameRequest) -> Result<Frame<T>, ProcessError> {
        let img = &self.image;
        let format = if img.has_alpha { MemoryFormat::R8g8b8a8 } else { MemoryFormat::R8g8b8 };
        let texture = T::try_from_slice(&img.pixels).internal_error()?;
        let mut frame = Frame::new(img.width, img.height, format, texture)?;
        frame.details.info_bit_depth = Some(8);
        frame.details.info_alpha_channel = Some(img.has_alpha);
        if let Some((x, y)) = img.dpi {
            frame.details.pixel_density = Some(PixelDensity::new(
                PixelsPerPhysicalDimension::new(x, PhysicalDimensionUnit::Inch),
                PixelsPerPhysicalDimension::new(y, PhysicalDimensionUnit::Inch),
            ));
        }
        Ok(frame)
    }
}

init_main_loader!(PdnLoader);
