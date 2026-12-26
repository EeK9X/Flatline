//! Windows' DLLs come from the System folder only, never from Flatline's own, where another program could have put a file
//! with the same name. The other half of `late.py`, which says how it works.

use windows::Win32::Foundation::HMODULE;
use windows::Win32::System::LibraryLoader::{
    GetModuleHandleW, GetProcAddress, LOAD_LIBRARY_SEARCH_SYSTEM32, LoadLibraryExA, SetDefaultDllDirectories,
};
use windows::core::PCSTR;

const MARK: u32 = 0x4554_414C;

/// A DLL in the import list (Windows' IMAGE_IMPORT_DESCRIPTOR): places counted from the program's start.
#[repr(C)]
struct Dll {
    names: u32,
    mark: u32,
    count: u32,
    name: u32,
    addresses: u32,
}

/// First thing in `main`: until then nothing from a DLL that `late.py` moved may be used.
pub fn load() {
    // SAFETY: walks this program's own import list, which Windows keeps in memory as the linker wrote it and `late.py`
    // checked it. Only the places for the functions' addresses are written, and nothing else runs yet.
    unsafe {
        _ = SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
        let Ok(HMODULE(base)) = GetModuleHandleW(None) else { return };
        let at = |rva: u32| base.cast::<u8>().add(rva as usize);
        let header = at(0x3C).cast::<u32>().read_unaligned();
        // The import list is the second of the 64-bit header's data directories.
        let mut entry = at(at(header + 24 + 112 + 8).cast::<u32>().read_unaligned()).cast::<Dll>();
        while (*entry).name != 0 {
            entry = entry.add(1);
        }
        // Not moved: a test or a build for trying things out.
        if (*entry).mark != MARK {
            return;
        }
        for i in 1..=(*entry).count as usize {
            let dll = &*entry.add(i);
            let name = PCSTR(at(dll.name));
            let Ok(module) = LoadLibraryExA(name, None, LOAD_LIBRARY_SEARCH_SYSTEM32) else { missing(name) };
            // Names to find, and where the program looks for the addresses.
            let mut from = at(dll.names).cast::<usize>();
            let mut to = at(dll.addresses).cast::<usize>();
            while *from != 0 {
                // A number instead of a name has the highest bit set; a name comes after a 2-byte hint.
                let number = *from >> 63 == 1;
                let function = if number { PCSTR((*from & 0xFFFF) as *const u8) } else { PCSTR(at(*from as u32 + 2)) };
                let Some(address) = GetProcAddress(module, function) else { missing(name) };
                *to = address as usize;
                (from, to) = (from.add(1), to.add(1));
            }
        }
    }
}

/// What Windows itself says for a DLL in the import list, as this is before anything of Flatline's can be shown.
fn missing(name: PCSTR) -> ! {
    use windows::Win32::System::Diagnostics::Debug::FatalAppExitA;
    // SAFETY: `name` is a text in this program.
    unsafe {
        let text = format!("This Windows misses a part Flatline needs: {}\0", name.to_string().unwrap_or_default());
        FatalAppExitA(0, PCSTR(text.as_ptr()));
    }
    std::process::exit(1)
}
