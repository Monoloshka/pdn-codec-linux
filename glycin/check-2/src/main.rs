//! glycin-pdn-check-2 ФАЙЛ.pdn ЭТАЛОН.png
//! Открывает файл клиентом glycin 4 через загрузчики протокола "2+" из системы
//! (в песочнице bubblewrap и без неё) и сравнивает пиксели с эталоном.

fn reference_rgba(path: &str) -> (u32, u32, Vec<u8>) {
    let mut dec = png::Decoder::new(std::fs::File::open(path).expect("эталон"));
    dec.set_transformations(png::Transformations::EXPAND | png::Transformations::ALPHA);
    let mut r = dec.read_info().unwrap();
    let mut buf = vec![0; r.output_buffer_size()];
    let info = r.next_frame(&mut buf).unwrap();
    (info.width, info.height, buf[..info.buffer_size()].to_vec())
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let (pdn, reference) = (&args[1], &args[2]);
    let (rw, rh, want) = reference_rgba(reference);
    let data = std::fs::read(pdn).unwrap();
    let mut bad = 0;
    for sel in [glycin::SandboxSelector::Bwrap, glycin::SandboxSelector::NotSandboxed] {
        let res = futures_lite::future::block_on(async {
            let mut loader = glycin::Loader::new_vec(data.clone());
            loader.sandbox_selector(sel);
            let mut image = loader.load().await?;
            let fmt = image.details().info_format_name().map(str::to_owned);
            let mime = image.mime_type().to_string();
            let frame = image.next_frame().await?;
            Ok::<_, glycin::Error>((fmt, mime, frame))
        });
        match res {
            Ok((fmt, mime, f)) => {
                let bpp = if format!("{:?}", f.memory_format()).to_lowercase().contains("a8") { 4 } else { 3 };
                let (w, h, stride) = (f.width(), f.height(), f.stride() as usize);
                let buf = f.buf_slice();
                let mut maxd = 0;
                for y in 0..h as usize {
                    for x in 0..w as usize {
                        let g = &buf[y * stride + x * bpp..y * stride + x * bpp + bpp];
                        let r = &want[(y * rw as usize + x) * 4..(y * rw as usize + x) * 4 + 4];
                        let ga = if bpp == 4 { g[3] } else { 255 };
                        let n = if r[3] == 0 { 0 } else { 3 };
                        for c in 0..n { maxd = maxd.max((g[c] as i32 - r[c] as i32).abs()); }
                        maxd = maxd.max((ga as i32 - r[3] as i32).abs());
                    }
                }
                let dpi = f.details().pixel_density().map(|d| format!("{}", d.dpi().display()));
                let ok = (w, h) == (rw, rh) && maxd <= 2;
                println!("{} песочница {:<12} {}x{} {:?} формат={:?} mime={} плотность={:?} макс.отклонение={}",
                         if ok { "OK  " } else { "FAIL" }, format!("{sel:?}"), w, h, f.memory_format(), fmt, mime, dpi, maxd);
                if !ok { bad += 1; }
            }
            Err(e) => { println!("FAIL песочница {sel:?}: {e}"); bad += 1; }
        }
    }
    std::process::exit(if bad == 0 { 0 } else { 1 });
}
