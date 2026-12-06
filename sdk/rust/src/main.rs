use std::io::{self, BufRead, Write};

fn main() -> io::Result<()> {
    let stdout = io::stdout();
    let mut out = stdout.lock();
    for line in io::stdin().lock().lines() {
        let line = line?;
        let seconds = line.split_once(':').and_then(|(_, n)| n.trim_end_matches('}').trim().parse::<u64>().ok()).unwrap_or(0);
        writeln!(out, "{{\"label\":\"System uptime\",\"text\":\"{} min\"}}", seconds / 60)?;
        out.flush()?;
    }
    Ok(())
}
