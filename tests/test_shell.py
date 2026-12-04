import os
from pathlib import Path
import random
import re
import shlex
import signal
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class ShellTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = tempfile.TemporaryDirectory(prefix="s3-build-", dir="/tmp")
        cls.addClassCleanup(build.cleanup)
        cls.binary = str(Path(build.name) / "s3")
        subprocess.run(
            ["clang", "-Wall", "-Wextra", "-Werror",
             *shlex.split(os.environ.get("S3_TEST_CFLAGS", "")),
             str(ROOT / "s3main.c"), str(ROOT / "s3.c"), "-o", cls.binary],
            check=True, capture_output=True, text=True,
        )

    def setUp(self):
        work = tempfile.TemporaryDirectory(prefix="s3-test-", dir="/tmp")
        self.addCleanup(work.cleanup)
        self.actual = Path(work.name).resolve() / "actual"
        self.reference = Path(work.name).resolve() / "reference"
        for folder in (self.actual, self.reference):
            (folder / "txt" / "dir with spaces").mkdir(parents=True)
            (folder / "logs").mkdir()
            (folder / "txt" / "phrases.txt").write_text(
                "burn bridges\nkeep going\nburn bright\nburn slowly\n"
            )
            (folder / "txt" / "with space.txt").write_text("spaced file\n")
            (folder / "logs" / "syslog").write_text("zebra\napple\nburn\n")

    def invoke(self, argv, cwd, data=None, env=None):
        process = subprocess.Popen(
            argv, cwd=cwd, env=env, text=True, start_new_session=True,
            stdin=subprocess.PIPE if data is not None else subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        try:
            out, err = process.communicate(data, timeout=10)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.communicate()
            self.fail("Command hung: " + repr(argv))
        return process.returncode, out, err

    @staticmethod
    def files(folder):
        return {
            str(path.relative_to(folder)): path.read_bytes()
            for path in folder.rglob("*") if path.is_file()
        }

    def equivalent(self, command):
        actual = self.invoke([self.binary, "-c", command], self.actual)
        reference = self.invoke(["/bin/sh", "-c", command], self.reference)
        self.assertEqual(actual[0], reference[0], (command, actual, reference))
        self.assertEqual(actual[2], "", (command, actual[2]))
        self.assertEqual(reference[2], "", (command, reference[2]))
        self.assertEqual(
            actual[1].replace(str(self.actual), "<cwd>"),
            reference[1].replace(str(self.reference), "<cwd>"),
            command,
        )
        self.assertEqual(self.files(self.actual), self.files(self.reference), command)

    def test_brief_examples_with_quotes(self):
        self.equivalent('echo "=== Full-Year Calendar ===" > txt/calendar.txt')
        self.equivalent(
            'mkdir results; cat txt/phrases.txt | sort | tac '
            '> results/reversed.txt; echo "Processing complete."'
        )
        self.equivalent(
            'echo "Start processing..."; '
            '(cd logs; cat syslog | sort > sorted_syslog.txt); '
            'echo "Finished writing sorted log."'
        )

    def test_empty_and_adjacent_quoted_words(self):
        self.equivalent(r"""printf '<%s>\n' "" '' a""b a" b"'c'""")
        self.equivalent(r"""printf '<%s>\n' 'it'\''s' a\ b""")
        self.equivalent(r"""printf '<%s>\n' "a'b" 'a"b'""")

    def test_backslash_rules(self):
        self.equivalent(r'''printf '<%s>\n' 'a\b' "a\qb" "a\\b" "a\"b" "\$"''')
        self.equivalent(r'''printf '<%s>\n' \> \| \; \( \) \\ \"''')

    def test_quoted_operators_are_words(self):
        self.equivalent('echo "<" ">" ">>" > out')
        self.equivalent('echo ">"">" > out')
        self.equivalent('echo "a;b|c(d)>e<f"')
        self.equivalent(r'echo \> > out')
        self.equivalent('echo hello > ">"')

    def test_quoted_filenames(self):
        self.equivalent('cat "txt/with space.txt"')
        self.equivalent('echo hello > "txt/out file.txt"; cat "txt/out file.txt"')
        self.equivalent('echo hello > "out"\'file\'')

    def test_redirection_preserves_other_arguments(self):
        self.equivalent('echo first > out second; cat out')
        self.equivalent(r"printf '<%s>\n' > out one two; cat out")
        self.equivalent('grep < txt/phrases.txt burn')
        self.equivalent('> leading.txt echo hello; cat leading.txt')

    def test_multiple_redirections(self):
        self.equivalent('sort < txt/phrases.txt > out; cat out')
        self.equivalent('echo first > out; echo second >> out; cat < out')
        self.equivalent('echo hello > first > second; cat second')

    def test_adjacent_operators(self):
        self.equivalent('echo hello>out;cat<out|tr a-z A-Z')
        self.equivalent('echo first>out;echo second>>out;cat out')

    def test_quotes_with_nested_groups_and_pipes(self):
        self.equivalent('(echo "a;b"; (echo "c|d")) | cat')
        self.equivalent('echo hello | (tr a-z A-Z)')
        self.equivalent(r"""(printf '<%s>\n' ")" "(" ";"); echo next""")
        self.equivalent('((echo hello) | tr a-z A-Z) | wc -w')
        self.equivalent('pwd; (cd txt; (cd ..; pwd); pwd); pwd')

    def test_subshell_redirections(self):
        self.equivalent('(echo hello)>out; cat out')
        self.equivalent('(cat)<txt/phrases.txt>out; cat out')
        self.equivalent('(echo hello)>out | wc -l; cat out')
        self.equivalent('echo ignored | (cat < txt/phrases.txt) | wc -l')

    def test_builtin_redirections_and_quoted_names(self):
        self.equivalent('"cd" "txt/dir with spaces"; pwd')
        self.equivalent('cd txt > out; pwd')
        self.equivalent('> before-cd cd txt; pwd')
        self.equivalent('exit > exit-output; echo SHOULD_NOT_RUN')

    def test_pipeline_builtins_stay_in_children(self):
        self.equivalent('cd txt | cat; pwd')
        self.equivalent('exit | cat; echo ALIVE')

    def test_invalid_line_is_not_partially_executed(self):
        for suffix in ['echo "unterminated', "echo 'unterminated", "echo trailing\\",
                       "(echo missing", "echo unexpected)", "echo a && echo b"]:
            with self.subTest(suffix=suffix):
                result = self.invoke(
                    [self.binary, "-c", "touch SHOULD_NOT_EXIST; " + suffix],
                    self.actual,
                )
                self.assertEqual(result[1], "")
                self.assertTrue(result[2])
                self.assertFalse((self.actual / "SHOULD_NOT_EXIST").exists())

    def test_redirection_errors_recover(self):
        for command in ['echo hi >', 'echo hi > < missing', 'cat < missing',
                        'echo hi > ""', 'echo hi > txt']:
            with self.subTest(command=command):
                result = self.invoke(
                    [self.binary, "-c", command + "; echo RECOVERED"], self.actual
                )
                self.assertEqual(result[1], "RECOVERED\n")
                self.assertTrue(result[2])

    def test_token_limit_is_explicit(self):
        prefix = r"printf '<%s>\n' "
        allowed = self.invoke(
            [self.binary, "-c", prefix + " ".join(["x"] * 125)], self.actual
        )
        self.assertEqual(allowed[1], "<x>\n" * 125)
        self.assertEqual(allowed[2], "")
        rejected = self.invoke(
            [self.binary, "-c", prefix + " ".join(["x"] * 126)], self.actual
        )
        self.assertEqual(rejected[1], "")
        self.assertIn("Too many command tokens", rejected[2])

    def test_input_limits_and_eof(self):
        prompt = re.compile(r"\[[^\n]* s3\]\$ ")
        for length in (1022, 1023):
            for ending in ("\n", ""):
                with self.subTest(length=length, ending=ending):
                    argument = "x" * (length - len("echo "))
                    code, out, err = self.invoke(
                        [self.binary], self.actual, "echo " + argument + ending
                    )
                    self.assertEqual(code, 0)
                    self.assertEqual(prompt.sub("", out).strip(), argument)
                    self.assertEqual(err, "")

        for length in (1024, 8000):
            argument = "x" * (length - len("echo "))
            code, out, err = self.invoke(
                [self.binary], self.actual,
                "echo " + argument + "\necho RECOVERED\nexit\n",
            )
            self.assertEqual(code, 0)
            self.assertEqual(prompt.sub("", out).strip(), "RECOVERED")
            self.assertEqual(err.count("Input too long"), 1)

        code, out, err = self.invoke([self.binary], self.actual, "")
        self.assertEqual((code, prompt.sub("", out).strip(), err), (0, "", ""))

    def test_interactive_syntax_error_recovers(self):
        code, out, err = self.invoke(
            [self.binary], self.actual, 'echo "unterminated\necho RECOVERED\nexit\n'
        )
        self.assertEqual(code, 0)
        self.assertIn("RECOVERED", out)
        self.assertIn("unterminated quote", err)

    def test_large_pipeline_and_early_reader_exit(self):
        self.equivalent('seq 1 100000 | cat | wc -l')
        self.equivalent('( (yes) ) | head -n 5')

    def test_invalid_pipeline_has_no_earlier_side_effects(self):
        result = self.invoke(
            [self.binary, "-c", 'echo SHOULD_NOT_RUN > marker | cat >'],
            self.actual,
        )
        self.assertEqual(result[1], "")
        self.assertIn("missing filename", result[2])
        self.assertFalse((self.actual / "marker").exists())

    def test_combinations_of_quoted_fragments(self):
        randomizer = random.Random(321)
        fragments = [
            "plain", '""', "''", '"two words"', "'a;b|c(d)>e<f'",
            r"a\ b", '"a\'b"', "'a\"b'", r'"\q"', r"\>", r"\\",
        ]
        for case in range(60):
            words = [
                "".join(randomizer.choice(fragments)
                        for _ in range(randomizer.randint(1, 4)))
                for _ in range(randomizer.randint(1, 6))
            ]
            with self.subTest(case=case):
                self.equivalent(r"printf '<%s>\n' " + " ".join(words))


if __name__ == "__main__":
    unittest.main()
