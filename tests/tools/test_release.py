"""tools/release/make_release.py: its own unittest tests (tools/release/test_make_release.py), collected as they are"""
import sys
import unittest

from testlib import ROOT

RELEASE = str(ROOT / 'tools' / 'release')
if RELEASE not in sys.path:
    sys.path.insert(0, RELEASE)  # test_make_release imports make_release by name

import test_make_release  # noqa: E402

# every TestCase class in it, so a class added there is run here without a change
globals().update({name: obj for name, obj in vars(test_make_release).items()
                  if isinstance(obj, type) and issubclass(obj, unittest.TestCase) and obj is not unittest.TestCase})
