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

namespace
{
namespace lunasvg
{

class SVGElement;
class SVGRenderState;

} // namespace lunasvg
} // namespace

namespace juce::detail
{

/*  Records how much work a LunaSVG document has asked for, and whether that is more than any
    reasonable document needs.

    Without these limits the time, memory and stack that a document needs can grow exponentially
    with its size.
*/
class LunaSvgLimits final
{
public:
    /*  The number of levels of nested elements, counting the copies that use elements make. While
        rendering, a reference to a pattern, mask, clip path or marker is only followed from within
        this many levels, so rendering goes at most twice as deep. The functions that walk the
        document are recursive, so this bounds the stack they use.
    */
    static constexpr size_t maxDepth = 128;

    // librsvg places the same limit on the elements that a document refers to
    static constexpr size_t maxNumNodesCopiedByUses = 500'000;

    /*  The number of references to a pattern, mask, clip path or marker that can be followed from
        the content of another one during a render. The rest of the document can only refer to them
        as many times as it has nodes, so those references aren't counted. Following a reference
        takes much longer than copying a node, so this limit is the lower one.
    */
    static constexpr size_t maxNumNestedReferences = 50'000;

    /*  Counts a level of recursion for as long as it exists.

        The bounding box of an element depends on the bounding boxes of its children, and of the
        clip paths and masks that it refers to, so finding it can go as deep as rendering does.
    */
    class [[nodiscard]] ScopedBoundingBoxLevel final
    {
    public:
        explicit ScopedBoundingBoxLevel (LunaSvgLimits& limitsIn);
        ~ScopedBoundingBoxLevel();

        bool isWithinLimit() const { return withinLimit; }

    private:
        LunaSvgLimits& limits;
        const bool withinLimit;

        JUCE_DECLARE_NON_COPYABLE (ScopedBoundingBoxLevel)
    };

    bool canAddChildTo (const lunasvg::SVGElement& parent);
    bool canCopyTargetOfUse (const lunasvg::SVGElement& use, const lunasvg::SVGElement& target);
    bool canRenderReference (const lunasvg::SVGRenderState& state);
    void beginRender();

    bool hasExceededLimit() const { return exceededLimit; }

private:
    bool require (bool isWithinLimit);

    size_t numNodesCopiedByUses = 0, numNestedReferences = 0, numBoundingBoxLevels = 0;
    bool exceededLimit = false;
};

} // namespace juce::detail
