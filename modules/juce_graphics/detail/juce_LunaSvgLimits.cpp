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

namespace juce::detail
{

struct LunaSvgSubtreeSize
{
    size_t numNodes = 1, numLevels = 1;
};

static size_t getLunaSvgDepth (const lunasvg::SVGElement& element)
{
    size_t depth = 0;

    for (auto* current = &element; current != nullptr; current = current->parentElement())
        ++depth;

    return depth;
}

static bool isLunaSvgPatternMaskClipPathOrMarker (const lunasvg::SVGElement& element)
{
    const auto id = element.id();

    return id == lunasvg::ElementID::ClipPath
        || id == lunasvg::ElementID::Marker
        || id == lunasvg::ElementID::Mask
        || id == lunasvg::ElementID::Pattern;
}

static LunaSvgSubtreeSize getSizeOfLunaSvgSubtreeCopiedByUse (const lunasvg::SVGElement& element)
{
    LunaSvgSubtreeSize result;

    // The content of a use element is the copy it made of its own target, which isn't copied again
    if (element.id() == lunasvg::ElementID::Use)
        return result;

    for (const auto& child : element.children())
    {
        const auto* childElement = lunasvg::toSVGElement (child.get());
        const auto childSize = childElement != nullptr ? getSizeOfLunaSvgSubtreeCopiedByUse (*childElement)
                                                       : LunaSvgSubtreeSize{};

        result.numNodes += childSize.numNodes;
        result.numLevels = jmax (result.numLevels, childSize.numLevels + 1);
    }

    return result;
}

LunaSvgLimits::ScopedBoundingBoxLevel::ScopedBoundingBoxLevel (LunaSvgLimits& limitsIn)
    : limits (limitsIn),
      withinLimit (limits.require (++limits.numBoundingBoxLevels <= 2 * maxDepth))
{
}

LunaSvgLimits::ScopedBoundingBoxLevel::~ScopedBoundingBoxLevel()
{
    --limits.numBoundingBoxLevels;
}

bool LunaSvgLimits::require (bool isWithinLimit)
{
    exceededLimit = exceededLimit || ! isWithinLimit;
    return ! exceededLimit;
}

bool LunaSvgLimits::canAddChildTo (const lunasvg::SVGElement& parent)
{
    return require (getLunaSvgDepth (parent) < maxDepth);
}

bool LunaSvgLimits::canCopyTargetOfUse (const lunasvg::SVGElement& use, const lunasvg::SVGElement& target)
{
    if (exceededLimit)
        return false;

    const auto copied = getSizeOfLunaSvgSubtreeCopiedByUse (target);

    numNodesCopiedByUses += copied.numNodes;

    return require (getLunaSvgDepth (use) + copied.numLevels <= maxDepth
                    && numNodesCopiedByUses <= maxNumNodesCopiedByUses);
}

bool LunaSvgLimits::canRenderReference (const lunasvg::SVGRenderState& state)
{
    if (exceededLimit)
        return false;

    size_t depth = 0;
    auto isNested = false;

    // The outermost state has no parent and no element
    for (auto* current = &state; current->parent() != nullptr; current = current->parent())
    {
        ++depth;
        isNested = isNested || isLunaSvgPatternMaskClipPathOrMarker (*current->element());
    }

    if (isNested)
        ++numNestedReferences;

    return require (depth <= maxDepth && numNestedReferences <= maxNumNestedReferences);
}

void LunaSvgLimits::beginRender()
{
    numNestedReferences = 0;
}

} // namespace juce::detail
