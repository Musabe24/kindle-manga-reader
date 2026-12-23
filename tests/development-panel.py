"""Exercise the native development panel with fake transport commands."""
import pathlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as work:
    folder = pathlib.Path(work)
    for name in ("enable", "wifi"):
        (folder / (name + ".sh")).write_text(
            f"""#!/bin/sh
path='{folder}/{name}.state'
case "$1" in
status) if [ -f "$path" ]; then echo '{name}: Aktiv'; else echo '{name}: Aus'; fi ;;
on) touch "$path"; echo '{name} einschalten erfolgreich' ;;
off) rm -f "$path"; echo '{name} ausgeschaltet' ;;
esac
""")
    # Turn USB on twice, WLAN on, then USB off. Close with the top-right button.
    taps = [(90, 490), (90, 490), (90, 920), (900, 490), (995, 65)]
    result = subprocess.run([*sys.argv[1:], work], check=True, capture_output=True,
                            text=True, timeout=15, input="".join(f"{x} {y} 0 0\n" for x, y in taps))
    output = result.stdout
    assert "Kindle Development" in output and "Status aktualisieren" in output, output
    assert output.count("enable einschalten erfolgreich") == 2, output
    assert "enable: Aktiv" in output and "enable ausgeschaltet" in output, output
    assert not (folder / "enable.state").exists() and (folder / "wifi.state").exists(), output
print("Kindle-Panel: Status, eigene Ein-/Ausschalter, wiederholtes Einschalten und getrennte Modi geprüft.")
