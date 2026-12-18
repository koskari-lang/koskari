# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.


"""
tests.reproducers.test_demand_applied_continuation

A continuation runs in the demand of the place it is applied, every
frame of it, and brings along only a demand call it captured

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import unittest

import pytest

import koskari.lib as lib

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(import-from asyncio sleep)

def waits []:
  (sleep 0)
  "waited"

def probe []:
  ;; whether this runs in demand, and what a wait made here does
  var result None
  try:
    set! result (waits)
  except [e Exception]:
    set! result (type e).__name__
  #((on-demand?) result)

def inner [ks]:
  (shift k (begin (ks.append k) None))
  (probe)

def two-frames [ks]:
  ;; the capture holds inner's frame and the one below it
  (reset (begin (var r (inner ks)) #(r (probe))))

def wound [ks]:
  ;; the same, attached in pieces around the dyn-wind
  (reset (dyn-wind None (begin (var r (inner ks)) #(r (probe))) None))

def own-demand [ks]:
  ;; the demand call is part of what is captured
  (reset (begin (var r (demand-call inner ks)) #(r (probe))))

def demand-within [ks]:
  ;; inner is the demand call, its frame the one with the mark
  (reset (demand-call inner ks))

def wound-demand [ks]:
  ;; the demand call is above a dyn-wind, so in a later piece
  (reset (begin
    (var r (dyn-wind None (demand-call inner ks) None))
    #(r (probe))))

def captured [make]:
  var ks #[]
  (make ks)
  (ks.__getitem__ 0)

def captured-in-demand [make]:
  var ks #[]
  (demand-call make ks)
  (ks.__getitem__ 0)

def plain [k]:
  var r (k None)
  #(r (probe))

def by-demand-call [k]:
  var r (demand-call k None)
  #(r (probe))

def by-demand-apply [k]:
  var r (demand-apply k #(None))
  #(r (probe))

def by-wrapper [k]:
  var r ((demand k) None)
  #(r (probe))

def by-apply [k]:
  var r (demand-call apply k #(None))
  #(r (probe))

def call-it [k]:
  (k None)

def by-function [k]:
  var r (demand-call call-it k)
  #(r (probe))

def tail-demand-call [k]:
  (demand-call k None)

def tail-demand-apply [k]:
  (demand-apply k #(None))

def left-by-call-cc []:
  ;; the transfer leaves the demand call for this frame
  var seen #[]
  var k (call/cc (lambda [k] k))
  seen.append 1
  when (< (len seen) 2):
    (demand-call k k)
  (probe)

def left-by-call-cc-tail []:
  var seen #[]
  var k (call/cc (lambda [k] k))
  seen.append 1
  (if (< (len seen) 2) (demand-call k k) (probe))

def probe-after-call-cc [ks]:
  ;; its frame is above the one a transfer to k keeps
  var n (call/cc (lambda [k] (begin (ks.append k) 0)))
  var r (probe)
  #(n r)

def left-from-a-helper []:
  var ks #[]
  var got (probe-after-call-cc ks)
  when (== (got.__getitem__ 0) 0):
    ((ks.__getitem__ 0) 1)
  #((got.__getitem__ 1) (probe))

def left-from-a-helper-by-demand-call []:
  var ks #[]
  var got (probe-after-call-cc ks)
  when (== (got.__getitem__ 0) 0):
    (demand-call (ks.__getitem__ 0) 1)
  #((got.__getitem__ 1) (probe))

def left-from-a-helper-by-tail-demand-call []:
  var ks #[]
  var got (probe-after-call-cc ks)
  (if (== (got.__getitem__ 0) 0)
      (demand-call (ks.__getitem__ 0) 1)
      #((got.__getitem__ 1) (probe)))

def entered-by-call-cc []:
  ;; the transfer goes back into the demand call it was captured in
  var ks #[]
  var got (demand-call probe-after-call-cc ks)
  when (== (got.__getitem__ 0) 0):
    ((ks.__getitem__ 0) 1)
  #((got.__getitem__ 1) (probe))

def go-back [k]:
  (k 1)

def replaced-root []:
  ;; go-back takes this frame's place, so the transfer replaces the
  ;; whole chain when this is the outermost frame
  var ks #[]
  var got (probe-after-call-cc ks)
  (if (== (got.__getitem__ 0) 0)
      (go-back (ks.__getitem__ 0))
      #((got.__getitem__ 1) (probe)))

def count-down [n]:
  (if (== n 0) "done" (demand-call apply count-down #((- n 1))))
"""


WAITS = (False, "waited")
REFUSED = (True, "KoskariSyncViolation")


class TestDemandAppliedContinuation(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        module = new_module("demand_applied_continuation")
        vars(module)["__file__"] = "<demand_applied_continuation>"
        await load_module_source_async(module, SRC)
        return vars(module)


    async def test_applied_outside_demand(self):
        ns = await self.load()
        for make in ('two-frames', 'wound'):
            with self.subTest(make=make):
                k = await ns['captured'](ns[make])
                self.assertEqual(
                    await ns['plain'](k), ((WAITS, WAITS), WAITS))


    async def test_applied_in_demand(self):
        # every frame of the copy is in demand, the caller is not
        ns = await self.load()
        for make in ('two-frames', 'wound'):
            k = await ns['captured'](ns[make])
            for form in ('by-demand-call', 'by-demand-apply', 'by-wrapper',
                         'by-apply', 'by-function'):
                with self.subTest(make=make, form=form):
                    self.assertEqual(
                        await ns[form](k), ((REFUSED, REFUSED), WAITS))
            for form in ('tail-demand-call', 'tail-demand-apply'):
                with self.subTest(make=make, form=form):
                    self.assertEqual(await ns[form](k), (REFUSED, REFUSED))


    async def test_applied_from_python_in_demand(self):
        ns = await self.load()
        for make in ('two-frames', 'wound'):
            with self.subTest(make=make):
                k = await ns['captured'](ns[make])
                self.assertEqual(
                    lib.demand_call(ns['call-it'], k), (REFUSED, REFUSED))


    async def test_an_application_in_demand_marks_only_its_own_copy(self):
        ns = await self.load()
        k = await ns['captured'](ns['two-frames'])
        self.assertEqual(
            await ns['by-function'](k), ((REFUSED, REFUSED), WAITS))
        self.assertEqual(await ns['plain'](k), ((WAITS, WAITS), WAITS))


    async def test_captured_in_demand_applied_outside(self):
        # the demand call is below the prompt, so it is not captured
        ns = await self.load()
        for make in ('two-frames', 'wound'):
            with self.subTest(make=make):
                k = await ns['captured-in-demand'](ns[make])
                self.assertEqual(
                    await ns['plain'](k), ((WAITS, WAITS), WAITS))
                self.assertEqual(
                    await ns['by-demand-call'](k),
                    ((REFUSED, REFUSED), WAITS))
                self.assertEqual(
                    await ns['plain'](k), ((WAITS, WAITS), WAITS))


    async def test_a_captured_demand_call_keeps_its_own_extent(self):
        ns = await self.load()
        for capture in ('captured', 'captured-in-demand'):
            for make in ('own-demand', 'wound-demand'):
                with self.subTest(capture=capture, make=make):
                    k = await ns[capture](ns[make])
                    self.assertEqual(
                        await ns['plain'](k), ((REFUSED, WAITS), WAITS))
            with self.subTest(capture=capture, make='demand-within'):
                k = await ns[capture](ns['demand-within'])
                self.assertEqual(await ns['plain'](k), (REFUSED, WAITS))


    async def test_a_transfer_out_of_demand_leaves_it(self):
        ns = await self.load()
        for name in ('left-by-call-cc', 'left-by-call-cc-tail'):
            with self.subTest(form=name):
                self.assertEqual(await ns[name](), WAITS)


    async def test_a_transfer_out_of_demand_settles_the_frames_it_puts_back(
            self):
        ns = await self.load()
        for name in ('left-from-a-helper',
                     'left-from-a-helper-by-demand-call',
                     'left-from-a-helper-by-tail-demand-call'):
            with self.subTest(form=name):
                self.assertEqual(await ns[name](), (WAITS, WAITS))


    async def test_a_transfer_into_a_demand_call_is_in_demand(self):
        ns = await self.load()
        self.assertEqual(await ns['entered-by-call-cc'](), (REFUSED, WAITS))


    async def test_a_transfer_that_replaces_the_whole_chain(self):
        ns = await self.load()
        self.assertEqual(await ns['replaced-root'](), (WAITS, WAITS))
        self.assertEqual(
            lib.demand_call(ns['replaced-root']), (REFUSED, REFUSED))
        self.assertEqual(
            ns['replaced-root']().demand(), (REFUSED, REFUSED))


    async def test_tail_demand_call_of_apply_takes_no_frames(self):
        ns = await self.load()
        self.assertEqual(await ns['count-down'](50000), "done")


# The end.
