#!/usr/bin/env -S python3 -I
# -*- coding: utf-8 -*-
"""Analyse the logs of boot D2-a after a read-only collection: python3 -I d2a-analyse.py DIR [--out DIR2]
DIR = the read-only collection of that boot. Logic and criteria: d2-analyse-lib.py. Exit code: 0 PASS, 1 FAIL, 2 INCOMPLETE, 3 run error."""
import os, sys, importlib.util
sys.dont_write_bytecode = True
_h = os.path.dirname(os.path.abspath(__file__)); _s = importlib.util.spec_from_file_location('d2lib', os.path.join(_h, 'd2-analyse-lib.py'))
L = importlib.util.module_from_spec(_s); _s.loader.exec_module(L)
if __name__ == '__main__': sys.exit(L.main('d2a'))
