#!/usr/bin/env python3
# Copyright (c) 2017-2020 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Qualifier checks between asset database flushes (fixed by e5ea80f, in v4.8.0). The same test as Evrmore's.

#TAG is removed from an address, then #TAG/#SECOND is added to it in a later block. Before the
asset caches are flushed, the in-memory check saw the pending removal of #TAG and refused a
restricted transfer to that address, although the sub-qualifier satisfies a "#TAG" verifier (and the
same node accepts it after a flush). Every node must give the after-flush answer.
"""

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal


class RestrictedQualifierMemoryTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [["-assetindex"]]

    def run_test(self):
        n0 = self.nodes[0]
        n0.generate(432)

        tag, sub = "#TAG", "#TAG/#SECOND"
        n0.issue("RESQ")
        n0.issuequalifierasset(tag)
        n0.generate(1)
        n0.issuequalifierasset(sub)
        issue_address = n0.getnewaddress()
        n0.addtagtoaddress(tag, issue_address)
        n0.generate(1)
        n0.issuerestrictedasset("$RESQ", 1000, tag, issue_address)
        n0.generate(1)

        holder = n0.getnewaddress()
        n0.addtagtoaddress(tag, holder)
        n0.generate(1)
        self.log.info("Remove %s from the holder, then add %s in a later block" % (tag, sub))
        n0.removetagfromaddress(tag, holder)
        n0.generate(1)
        assert_equal(n0.checkaddresstag(holder, tag), False)
        n0.addtagtoaddress(sub, holder)
        n0.generate(1)
        assert_equal(n0.checkaddresstag(holder, sub), True)

        self.log.info("A restricted transfer to the holder is accepted before any flush")
        n0.transfer("$RESQ", 10, holder)
        n0.generate(1)
        assert_equal(n0.listassetbalancesbyaddress(holder)["$RESQ"], 10)


if __name__ == '__main__':
    RestrictedQualifierMemoryTest().main()
