// SPDX-License-Identifier: MPL-2.0

//! x86_64 userspace benchmark for disabled Dynamic Debug gates.
//!
//! Build with `rustc -O` for the atomic backend or add
//! `--cfg static_branch` for the five-byte NOP backend.

use std::{hint::black_box, time::Instant};

#[cfg(not(static_branch))]
use std::sync::atomic::{AtomicU8, Ordering};

#[cfg(not(static_branch))]
static FLAGS: [AtomicU8; 32] = [const { AtomicU8::new(0) }; 32];

#[cold]
#[inline(never)]
fn emit(site: usize) {
    black_box(site);
}

#[cfg(not(static_branch))]
macro_rules! gate {
    ($flags:ident, $site:literal) => {
        if $flags[$site].load(Ordering::Relaxed) & 1 != 0 {
            emit($site);
        }
    };
}

#[cfg(static_branch)]
macro_rules! gate {
    ($flags:ident, $site:literal) => {
        let enabled = 'branch: {
            // Both successors are declared. The initial NOP preserves
            // registers, flags and stack, and falls through to false.
            unsafe {
                std::arch::asm!(
                    ".byte 0x0f, 0x1f, 0x44, 0, 0",
                    "/* {on} */",
                    on = label { break 'branch true },
                    options(nostack, preserves_flags),
                );
            }
            false
        };
        if enabled {
            emit($site);
        }
    };
}

macro_rules! measure {
    ($name:ident, $($site:literal),+ $(,)?) => {
        #[inline(never)]
        fn $name(iterations: u64) {
            #[cfg(not(static_branch))]
            let flags = black_box(&FLAGS);
            for _ in 0..iterations {
                $(gate!(flags, $site);)+
            }
        }
    };
}

measure!(one, 0);
measure!(
    many, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24,
    25, 26, 27, 28, 29, 30, 31,
);

fn main() {
    let mode = std::env::args().nth(1).expect("expected one or many");
    let (run, sites, iterations): (fn(u64), u64, u64) = match mode.as_str() {
        "one" => (one, 1, 250_000_000),
        "many" => (many, 32, 40_000_000),
        _ => panic!("expected one or many"),
    };
    run(iterations / 10);
    let start = Instant::now();
    run(iterations);
    let elapsed = start.elapsed().as_secs_f64();
    println!(
        "{mode},{elapsed:.9},{:.6}",
        elapsed * 1e9 / (iterations * sites) as f64
    );
}
