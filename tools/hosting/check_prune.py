"""Exercise release reclamation with real files and the deployment lock."""

from pathlib import Path
import subprocess
import tempfile
import unittest


class Prune(unittest.TestCase):
    def test_current_and_active_release_are_retained(self):
        script = Path(__file__).with_name("prune.sh")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / ".litryn-build-root").touch()
            sessions = root / "run/sessions"
            sessions.mkdir(parents=True)
            releases = root / "releases"
            releases.mkdir()
            for name in ("current", "active", "unused", "incomplete"):
                release = releases / name
                release.mkdir()
                if name != "incomplete":
                    (release / ".build-complete").touch()
            (root / "current").symlink_to(releases / "current")
            session = sessions / "test"
            session.mkdir()
            # Missing lease must fail closed, without deleting any release.
            result = subprocess.run(["bash", str(script), tmp], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertTrue((releases / "unused").exists())
            (session / "release-path").write_text(str(releases / "active"))
            subprocess.run(["bash", str(script), tmp], check=True, capture_output=True)
            self.assertFalse((releases / "unused").exists())
            for name in ("current", "active", "incomplete"):
                self.assertTrue((releases / name).is_dir())
            (session / "release-path").unlink()
            session.rmdir()
            subprocess.run(["bash", str(script), tmp], check=True, capture_output=True)
            self.assertFalse((releases / "active").exists())
            self.assertTrue((releases / "current").is_dir())


if __name__ == "__main__":
    unittest.main()
