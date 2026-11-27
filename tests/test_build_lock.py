import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parent.parent
COMMON = ROOT / "build-common.sh"


class BuildLockTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.lock = self.directory / ".build-lock"
        self.env = os.environ | {
            "BUILD_CACHE": "build-wsl",
            "BUILD_NAME": "test",
            "BUILD_COMMON": str(COMMON),
        }

    def run_script(self, body):
        return subprocess.run(
            ["bash", "-c", 'source "$BUILD_COMMON"; ' + body],
            cwd=self.directory,
            env=self.env,
            capture_output=True,
            text=True,
            timeout=10,
        )

    def test_existing_lock_is_not_removed_by_failed_acquisition(self):
        self.lock.write_text("another build")
        result = self.run_script("acquire_build_lock")
        self.assertNotEqual(result.returncode, 0)
        self.assertTrue(self.lock.exists())
        self.assertEqual(self.lock.read_text(), "another build")

    def test_successful_acquisition_removes_its_own_lock(self):
        result = self.run_script('acquire_build_lock; test -f "$LOCK_FILE"')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(self.lock.exists())

    def test_second_process_cannot_remove_a_live_build_lock(self):
        holder = subprocess.Popen(
            [
                "bash",
                "-c",
                'source "$BUILD_COMMON"; acquire_build_lock; '
                'printf "locked\\n"; read -r',
            ],
            cwd=self.directory,
            env=self.env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        try:
            self.assertEqual(holder.stdout.readline(), "locked\n")
            result = self.run_script("acquire_build_lock")
            self.assertNotEqual(result.returncode, 0)
            self.assertTrue(self.lock.exists())
        finally:
            holder.communicate(input="\n", timeout=10)
        self.assertEqual(holder.returncode, 0)
        self.assertFalse(self.lock.exists())

    def test_terminated_owner_releases_its_lock(self):
        holder = subprocess.Popen(
            [
                "bash",
                "-c",
                'source "$BUILD_COMMON"; acquire_build_lock; '
                'printf "locked\\n"; read -r',
            ],
            cwd=self.directory,
            env=self.env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        try:
            self.assertEqual(holder.stdout.readline(), "locked\n")
            holder.terminate()
            holder.communicate(timeout=10)
            self.assertNotEqual(holder.returncode, 0)
            self.assertFalse(self.lock.exists())
        finally:
            if holder.poll() is None:
                holder.kill()
                holder.communicate()


if __name__ == "__main__":
    unittest.main()
