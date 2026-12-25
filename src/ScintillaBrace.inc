// Adapted from Document::BraceMatch in the bundled Scintilla fork (see its License.txt).
const auto& scanners = simd::GetScanners();
const auto find = direction > 0 ? scanners.forward : scanners.reverse;
while (IsValidIndex(position, length))
{
    size_t available;
    const char* segment;
    if (direction > 0)
    {
        segment = cbView.SegmentAt(position, available);
    }
    else if (cbView.provider)
    {
        segment = cbView.SegmentBefore(position + 1, available);
    }
    else
    {
        const bool first = static_cast<size_t>(position) < cbView.length1;
        const size_t start = first ? 0 : cbView.length1;
        segment = (first ? cbView.segment1 : cbView.segment2) + start;
        available = position + 1 - start;
    }
    const bool plain = position > endStylePos && chBrace <= safeChar && chSeek <= safeChar;
    if (plain && direction < 0)
    {
        // Do not let a styled prefix force individual callbacks throughout an unstyled suffix.
        const auto count = (std::min)(available, static_cast<size_t>(position - endStylePos));
        segment += available - count;
        available = count;
    }
    const auto offset = find(segment, available, chBrace, chSeek, plain ? &depth : nullptr);
    if (offset == available)
    {
        position += direction * static_cast<Sci::Position>(available);
        continue;
    }
    position +=
        direction > 0 ? static_cast<Sci::Position>(offset) : -static_cast<Sci::Position>(available - 1 - offset);
    if (plain)
    {
        return position;
    }
    const unsigned char ch = segment[offset];
    if ((position > endStylePos || StyleIndexAt(position) == styBrace) &&
        (ch <= safeChar || position == MovePositionOutsideChar(position, direction, false)))
    {
        depth += ch == chBrace ? 1 : -1;
        if (!depth)
        {
            return position;
        }
    }
    position += direction;
}
return -1;
