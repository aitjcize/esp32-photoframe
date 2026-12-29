"""Tests for get_version.py: which GitHub repository a remote is."""

import unittest

from get_version import github_repo


class GithubRepoTest(unittest.TestCase):
    def test_remotes_on_github(self):
        for url in (
            "git@github.com:owner/repo.git",
            "ssh://git@github.com/owner/repo.git",
            "https://github.com/owner/repo.git",
            "https://github.com/owner/repo",
            "https://github.com/owner/repo/",
            "https://user:token@github.com/owner/repo.git",
            "https://www.GitHub.com/owner/repo",
            "ssh://git@github.com:22/owner/repo.git",
            "ssh://git@ssh.github.com:443/owner/repo.git",
            "git@github.com:/owner/repo.git",
        ):
            self.assertEqual(github_repo(url), "owner/repo", url)
        # Only the ending is cut off
        self.assertEqual(
            github_repo("https://github.com/owner/owner.github.io.git"),
            "owner/owner.github.io",
        )

    def test_remotes_elsewhere(self):
        for url in (
            "",
            "https://gitlab.com/owner/repo.git",
            "https://github.com.example.org/owner/repo.git",
            "https://notgithub.com/owner/repo.git",
            "https://github.com:x@example.org/owner/repo.git",
            "https://example.org/github.com/owner/repo.git",
            "https://example.org/?u=https://github.com/owner/repo",
            "git@example.org:github.com/repo.git",
        ):
            self.assertIsNone(github_repo(url), url)


if __name__ == "__main__":
    unittest.main()
