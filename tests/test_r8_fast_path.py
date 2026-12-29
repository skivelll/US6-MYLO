"""Order guard for the separately applicable R8 setup optimization."""
from pathlib import Path
import unittest

class FastPath(unittest.TestCase):
    def test_timer_probe_precedes_application_registration(self):
        text = (Path(__file__).resolve().parents[1]/"firmware/main.cpp").read_text(encoding="utf-8")
        setup = text.split("void setup() {",1)[1]
        early = setup.index("mylo_setup_marker();")
        probe = setup.index("board::sleep_probe_usb();")
        restore = setup.index("board::sleep_restore();")
        ownership = setup.index("sdboard::signals.owner=xTaskGetCurrentTaskHandle();")
        wifi = setup.index("WiFi.onEvent(sdboard::wifiEvent);")
        sd = setup.index("SPI.begin(")
        self.assertLess(early,probe)
        self.assertLess(probe,restore)
        self.assertLess(restore,ownership)
        self.assertLess(ownership,wifi)
        self.assertLess(wifi,sd)

if __name__ == "__main__":
    unittest.main()
