"""Windows wrapper contract with a fake IDF, no SDK downloads or compilation."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).with_name('idf.ps1')
SHELL = os.environ.get('IDF_TEST_POWERSHELL', 'pwsh')


def quote(value):
    return "'" + str(value).replace("'", "''") + "'"


@unittest.skipUnless(os.name == 'nt' and shutil.which(SHELL), 'Windows PowerShell required')
class IdfWrapperTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='idf wrapper ')
        cls.addClassCleanup(cls.temp.cleanup)
        # Windows runner TEMP may use an 8.3 alias; PowerShell expands it.
        cls.root = Path(cls.temp.name).resolve()
        cls.tools = cls.root / 'tools'
        subprocess.run([sys.executable, '-m', 'venv', '--without-pip',
                        str(cls.tools / 'python/v6.1/venv')], check=True, capture_output=True)
        for folder in ('cmake/1/bin', 'ninja/1', 'riscv32-esp-elf/1/riscv32-esp-elf/bin',
                       'riscv32-esp-elf-gdb/1/riscv32-esp-elf-gdb/bin'):
            (cls.tools / folder).mkdir(parents=True)
        (cls.root / 'idf/tools').mkdir(parents=True)
        (cls.root / 'idf/tools/idf.py').write_text(
            "import json, os, sys\n"
            "from pathlib import Path\n"
            "Path(os.environ['WRAPPER_REPORT']).write_text(json.dumps({"
            "'args': sys.argv[1:], 'env': dict(os.environ)}))\n"
            "sys.exit(int(os.environ.get('WRAPPER_EXIT', '0')))\n")

    def checkout(self, path, git_file=None):
        """Copy the wrapper into a fake checkout; git_file makes it a linked worktree."""
        tools = path / 'firmware-esp32/tools'
        tools.mkdir(parents=True, exist_ok=True)
        shutil.copy2(SCRIPT, tools / 'idf.ps1')
        if git_file is None:
            (path / '.git').mkdir(exist_ok=True)
        else:
            (path / '.git').write_text(git_file)
        return tools / 'idf.ps1'

    def invoke(self, *options, cache=True, exit_code=0, location=None, script=SCRIPT, base_dir=None):
        cache_bin = self.root / 'cache bin'
        cache_bin.mkdir(exist_ok=True)
        (cache_bin / 'ccache.cmd').write_text('@exit /b 0\n')
        report = self.root / 'report.json'
        report.unlink(missing_ok=True)
        env = dict(os.environ, IDF_PATH=str(self.root / 'idf'),
                   IDF_TOOLS_PATH=str(self.tools), IDF_CCACHE_ENABLE='0',
                   CCACHE_COMPILERCHECK='mtime', CCACHE_MAXSIZE='2G',
                   CCACHE_DIR=str(self.root / 'compiler cache'),
                   WRAPPER_REPORT=str(report), WRAPPER_EXIT=str(exit_code))
        for name in ('CCACHE_BASEDIR', 'CCACHE_NOHASHDIR', 'CCACHE_HASHDIR'):
            env.pop(name, None)
        if base_dir is not None:
            env['CCACHE_BASEDIR'] = str(base_dir)
        env['PATH'] = str(Path(os.environ['SystemRoot']) / 'System32')
        if cache:
            env['PATH'] = str(cache_bin) + ';' + env['PATH']
        change_location = f"Set-Location {quote(location)}; " if location else ''
        command = (
            "$ErrorActionPreference = 'Stop'; "
            + change_location +
            "$before = @{}; Get-ChildItem Env: | ForEach-Object { $before[$_.Name] = $_.Value }; "
            "$caught = $null; try { "
            f"& {quote(script)} {' '.join(options)} -IdfArguments "
            "@('-B','build-production','-D','SDKCONFIG=sdkconfig.local-production',"
            "'-D','SDKCONFIG_DEFAULTS=sdkconfig.defaults','-D','MM_DEVELOPMENT_BUILD=OFF','app'); "
            "$code = $LASTEXITCODE } catch { $caught = $_ }; "
            "$after = @{}; Get-ChildItem Env: | ForEach-Object { $after[$_.Name] = $_.Value }; "
            "foreach ($key in @($before.Keys) + @($after.Keys)) { "
            "if ($key -ne '_' -and $before[$key] -cne $after[$key]) { throw ('Environment leaked: ' + $key) } }; "
            "if ($caught) { throw $caught }; "
            "exit $code")
        result = subprocess.run([shutil.which(SHELL), '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', command],
                                env=env, capture_output=True, text=True)
        return result, json.loads(report.read_text()) if report.exists() else None

    def test_opt_in_environment_arguments_and_native_failure(self):
        result, data = self.invoke('-Ccache', exit_code=37)
        self.assertEqual(37, result.returncode, result.stderr)
        self.assertEqual(['-B', 'build-production', '-D', 'SDKCONFIG=sdkconfig.local-production',
                          '-D', 'SDKCONFIG_DEFAULTS=sdkconfig.defaults', '-D',
                          'MM_DEVELOPMENT_BUILD=OFF', 'app'], data['args'])
        self.assertEqual('1', data['env']['IDF_CCACHE_ENABLE'])
        self.assertEqual('content', data['env']['CCACHE_COMPILERCHECK'])
        self.assertEqual('1G', data['env']['CCACHE_MAXSIZE'])
        self.assertEqual(str(self.root / 'compiler cache'), data['env']['CCACHE_DIR'])
        self.assertEqual('1', data['env']['CCACHE_NOHASHDIR'])
        self.assertTrue(data['env']['CCACHE_BASEDIR'])

    def test_no_opt_in_preserves_existing_cache_policy(self):
        result, data = self.invoke(cache=False)
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual('0', data['env']['IDF_CCACHE_ENABLE'])
        self.assertEqual('mtime', data['env']['CCACHE_COMPILERCHECK'])
        self.assertEqual('2G', data['env']['CCACHE_MAXSIZE'])
        self.assertNotIn('CCACHE_BASEDIR', data['env'])
        self.assertNotIn('CCACHE_NOHASHDIR', data['env'])

    def test_base_dir_is_main_checkout_for_all_worktrees(self):
        main = self.root / 'repo main'
        plain = self.checkout(main)
        absolute_meta = main / '.git/worktrees/absolute'
        absolute_meta.mkdir(parents=True, exist_ok=True)
        (absolute_meta / 'commondir').write_text('../..\n')
        absolute = self.checkout(main / '.worktrees/absolute',
                                 f'gitdir: {absolute_meta.as_posix()}\n')
        # Relative gitdir (worktree.useRelativePaths) without a commondir file.
        (main / '.git/worktrees/relative').mkdir(parents=True, exist_ok=True)
        relative = self.checkout(main / '.claude/worktrees/relative',
                                 'gitdir: ../../../.git/worktrees/relative\n')
        for script in (plain, absolute, relative):
            with self.subTest(script=script):
                result, data = self.invoke('-Ccache', script=script)
                self.assertEqual(0, result.returncode, result.stderr)
                self.assertEqual(str(main), data['env']['CCACHE_BASEDIR'])
                self.assertEqual('1', data['env']['CCACHE_NOHASHDIR'])

    def test_unresolvable_worktree_keeps_own_checkout_as_base_dir(self):
        lone = self.root / 'lone worktree'
        script = self.checkout(lone, 'gitdir: C:/does/not/exist/.git/worktrees/lone\n')
        result, data = self.invoke('-Ccache', script=script)
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual(str(lone), data['env']['CCACHE_BASEDIR'])

    def test_explicit_and_inherited_base_dir(self):
        location = self.root / 'working directory'
        location.mkdir(exist_ok=True)
        result, data = self.invoke('-Ccache', '-CcacheBaseDir', quote('relative base'), location=location)
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual(str(location / 'relative base'), data['env']['CCACHE_BASEDIR'])
        result, data = self.invoke('-Ccache', base_dir=self.root / 'inherited base')
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual(str(self.root / 'inherited base'), data['env']['CCACHE_BASEDIR'])
        result, data = self.invoke('-Ccache', '-CcacheBaseDir', quote('Env:PATH'))
        self.assertNotEqual(0, result.returncode)
        self.assertIn('CcacheBaseDir must refer to a filesystem directory', result.stderr)
        self.assertIsNone(data)

    def test_missing_explicit_cache_fails_before_idf(self):
        result, data = self.invoke('-Ccache', cache=False)
        self.assertNotEqual(0, result.returncode)
        self.assertIn('ccache is missing', result.stderr)
        self.assertIsNone(data)

    def test_relative_cache_uses_powershell_location(self):
        location = self.root / 'working directory'
        location.mkdir(exist_ok=True)
        result, data = self.invoke('-Ccache', '-CcacheDir', quote('relative cache'), location=location)
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual(str(location / 'relative cache'), data['env']['CCACHE_DIR'])

    def test_non_filesystem_cache_fails_and_restores_environment(self):
        result, data = self.invoke('-Ccache', '-CcacheDir', quote('Env:CCACHE_DIR'))
        self.assertNotEqual(0, result.returncode)
        self.assertIn('CcacheDir must refer to a filesystem directory', result.stderr)
        self.assertNotIn('Environment leaked', result.stderr)
        self.assertIsNone(data)

    def test_eim_cache_detection_and_explicit_directory(self):
        cache = self.tools / 'ccache/1/ccache-test/ccache.exe'
        cache.parent.mkdir(parents=True, exist_ok=True)
        cache.write_bytes(b'not executed: fake IDF only inspects environment')
        try:
            result, data = self.invoke('-Ccache', '-CcacheDir', quote(self.root / 'override'), cache=False)
            self.assertEqual(0, result.returncode, result.stderr)
            self.assertEqual(str(self.root / 'override'), data['env']['CCACHE_DIR'])
            self.assertIn(str(cache.parent), data['env']['PATH'])
        finally:
            cache.unlink()


if __name__ == '__main__':
    unittest.main()
