//! glycin-pdn-check ФАЙЛ.pdn ЭТАЛОН.png
//! Открывает файл через установленные в систему загрузчики glycin (как GNOME Loupe),
//! в песочнице bubblewrap и без неё, и сравнивает пиксели с эталоном.
use gdk4::prelude::*;

fn rgba(t: &gdk4::Texture) -> Vec<u8> {
    let (w, h) = (t.width() as usize, t.height() as usize);
    let mut d = gdk4::TextureDownloader::new(t);
    d.set_format(gdk4::MemoryFormat::R8g8b8a8);
    let (bytes, stride) = d.download_bytes();
    let mut out = Vec::with_capacity(w * h * 4);
    for y in 0..h {
        out.extend_from_slice(&bytes[y * stride..y * stride + w * 4]);
    }
    out
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let (pdn, reference) = (&args[1], &args[2]);
    let want = gdk4::Texture::from_filename(reference).expect("эталон не читается");
    let want_px = rgba(&want);
    let mut bad = 0;
    for mech in [glycin::SandboxMechanism::Bwrap, glycin::SandboxMechanism::NotSandboxed] {
        let res = async_global_executor::block_on(async {
            let mut loader = glycin::Loader::new(gio::File::for_path(pdn));
            loader.sandbox_mechanism(Some(mech));
            let image = loader.load().await?;
            let info = (image.info().width, image.info().height, image.format_name(), image.mime_type());
            let frame = image.next_frame().await?;
            Ok::<_, glycin::Error>((info, frame.texture))
        });
        match res {
            Ok(((w, h, fmt, mime), tex)) => {
                let got = rgba(&tex);
                // у полностью прозрачного пикселя цвет не виден и после premultiply не сохраняется:
                // сравниваем только альфу; у остальных - все каналы
                let mut maxd = 0;
                for (g, w) in got.chunks_exact(4).zip(want_px.chunks_exact(4)) {
                    let n = if w[3] == 0 { 0 } else { 3 };
                    for c in (0..n).chain(3..4) {
                        maxd = maxd.max((g[c] as i32 - w[c] as i32).abs());
                    }
                }
                if std::env::var_os("PDN_CHECK_DEBUG").is_some() {
                    for i in [0usize, 1, 2, 100, 320, 321 * 60 + 5] {
                        println!("   пиксель {i}: получено {:?} эталон {:?}", &got[i * 4..i * 4 + 4], &want_px[i * 4..i * 4 + 4]);
                    }
                }
                let ok = (tex.width(), tex.height()) == (want.width(), want.height()) && maxd <= 2;
                println!("{} песочница {:<12} {}x{} формат={:?} mime={} макс.отклонение={}",
                         if ok { "OK  " } else { "FAIL" }, format!("{mech:?}"), w, h, fmt, mime, maxd);
                if !ok { bad += 1; }
            }
            Err(e) => { println!("FAIL песочница {mech:?}: {e}"); bad += 1; }
        }
    }
    std::process::exit(if bad == 0 { 0 } else { 1 });
}
