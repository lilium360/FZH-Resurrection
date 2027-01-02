//! The emulator's log of the last time the game was played. The emulator also starts to prepare the
//! shaders, whenever the launcher opens with something new, and writes the same file: that must not
//! take the place of a match somebody is about to report.

use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};

/// The log itself and, past its size limit, its latest lines, oldest first.
const PARTS: [&str; 3] = ["shad_log.txt", "shad_log.tail.old.txt", "shad_log.tail.txt"];
/// Beside the log while the last start was only to prepare the shaders.
const PREPARED: &str = "shad_log.prepared";

/// A preparation by a launcher that left no mark, told by its last line.
fn prepared(log_file: &Path) -> bool {
    const END: u64 = 4096;
    let Ok(mut file) = std::fs::File::open(log_file) else { return false };
    let size = file.metadata().map_or(0, |m| m.len());
    let mut end = Vec::new();
    let read = file.seek(SeekFrom::Start(size.saturating_sub(END))).is_ok() && file.read_to_end(&mut end).is_ok();
    read && String::from_utf8_lossy(&end).contains("PipelineCache: Shaders prepared")
}

fn kept(part: &str) -> String {
    part.replace("shad_log", "shad_log.previous")
}

/// Before a start: a played session's log is kept as `shad_log.previous*.txt`, a preparation's is
/// not.
pub fn set_aside(log_file: &Path, prepare: bool) {
    let mark = log_file.with_file_name(PREPARED);
    let played = log_file.is_file() && !mark.is_file() && !prepared(log_file);
    for part in PARTS {
        let (now, then) = (log_file.with_file_name(part), log_file.with_file_name(kept(part)));
        if played {
            let _ = std::fs::remove_file(&then);
            let _ = std::fs::rename(&now, &then);
        }
        let _ = std::fs::remove_file(&now);
    }
    if prepare {
        let _ = log_file.parent().map(std::fs::create_dir_all);
        let _ = std::fs::write(&mark, "");
    } else {
        let _ = std::fs::remove_file(&mark);
    }
}

/// The parts of the last played session's log that a preparation has since been written over, if
/// one has.
pub fn played_before(log_file: &Path) -> Vec<PathBuf> {
    if !log_file.with_file_name(PREPARED).is_file() {
        return Vec::new();
    }
    PARTS.iter().map(|part| log_file.with_file_name(kept(part))).filter(|p| p.is_file()).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_preparation_does_not_take_the_match_away() {
        let dir = std::env::temp_dir().join(format!("fzh-gamelog-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let log = dir.join("shad_log.txt");
        let read = |name: &str| std::fs::read_to_string(dir.join(name)).unwrap_or_default();

        set_aside(&log, false);
        std::fs::write(&log, "match 1").unwrap();
        std::fs::write(dir.join("shad_log.tail.txt"), "end of match 1").unwrap();
        assert!(played_before(&log).is_empty());
        for round in ["preparation 1", "preparation 2"] {
            set_aside(&log, true);
            assert!(!log.exists());
            std::fs::write(&log, round).unwrap();
            assert_eq!((read("shad_log.previous.txt"), read("shad_log.previous.tail.txt")), ("match 1".into(), "end of match 1".into()));
            assert_eq!(played_before(&log).len(), 2);
        }
        // Played again: the match before is still there, until the next start.
        set_aside(&log, false);
        std::fs::write(&log, "match 2").unwrap();
        assert!(played_before(&log).is_empty());
        set_aside(&log, false);
        assert_eq!((read("shad_log.previous.txt"), read("shad_log.previous.tail.txt")), ("match 2".into(), String::new()));
        // What a launcher before this one left: the preparation's log, without the mark.
        std::fs::write(&log, "...\n<Info> vk_pipeline_cache.cpp:362 PipelineCache: Shaders prepared\n").unwrap();
        set_aside(&log, true);
        assert_eq!(read("shad_log.previous.txt"), "match 2");
        let _ = std::fs::remove_dir_all(&dir);
    }
}
