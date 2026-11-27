/*
  ==============================================================================

   This file is part of the JUCE framework.
   Copyright (c) Raw Material Software Limited

   JUCE is an open source framework subject to commercial or open source
   licensing.

   By downloading, installing, or using the JUCE framework, or combining the
   JUCE framework with any other source code, object code, content or any other
   copyrightable work, you agree to the terms of the JUCE End User Licence
   Agreement, and all incorporated terms including the JUCE Privacy Policy and
   the JUCE Website Terms of Service, as applicable, which will bind you. If you
   do not agree to the terms of these agreements, we will not license the JUCE
   framework to you, and you must discontinue the installation or download
   process and cease use of the JUCE framework.

   JUCE End User Licence Agreement: https://juce.com/legal/juce-9-licence/
   JUCE Privacy Policy: https://juce.com/juce-privacy-policy
   JUCE Website Terms of Service: https://juce.com/juce-website-terms-of-service/

   Or:

   You may also use this code under the terms of the AGPLv3:
   https://www.gnu.org/licenses/agpl-3.0.en.html

   THE JUCE FRAMEWORK IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL
   WARRANTIES, WHETHER EXPRESSED OR IMPLIED, INCLUDING WARRANTY OF
   MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE, ARE DISCLAIMED.

  ==============================================================================
*/

namespace juce
{

class HeapBlockTest final : public UnitTest
{
public:
    HeapBlockTest()
        : UnitTest ("HeapBlock", UnitTestCategories::memory) {}

    void runTest() final
    {
        // The number of bytes needed for this many ints doesn't fit in a size_t. It's volatile so that
        // compilers can't work out that the allocations always fail, and warn about unreachable code.
        volatile auto tooManyElements = std::numeric_limits<size_t>::max() / 2;

        testCase ("Allocating more bytes than a size_t can hold fails", [&]
        {
            expect (HeapBlock<int> (tooManyElements) == nullptr);
            expect (HeapBlock<int> (tooManyElements, true) == nullptr);

            HeapBlock<int> block (1);
            expect (block != nullptr);

            block.malloc (tooManyElements);
            expect (block == nullptr);

            block.calloc (tooManyElements);
            expect (block == nullptr);

            block.allocate (tooManyElements, false);
            expect (block == nullptr);

            block.allocate (tooManyElements, true);
            expect (block == nullptr);
        });

       #if ! JUCE_EXCEPTIONS_DISABLED
        testCase ("Allocating more bytes than a size_t can hold throws if the block throws on failure", [&]
        {
            using ThrowingBlock = HeapBlock<int, true>;

            expectThrowsType (ThrowingBlock (tooManyElements), std::bad_alloc);
            expectThrowsType (ThrowingBlock (tooManyElements, true), std::bad_alloc);

            ThrowingBlock block (1);

            expectThrowsType (block.malloc (tooManyElements), std::bad_alloc);
            expectThrowsType (block.calloc (tooManyElements), std::bad_alloc);
            expectThrowsType (block.allocate (tooManyElements, false), std::bad_alloc);
            expectThrowsType (block.allocate (tooManyElements, true), std::bad_alloc);
            expectThrowsType (block.realloc (tooManyElements), std::bad_alloc);
        });
       #endif
    }
};

static HeapBlockTest heapBlockTest;

} // namespace juce
