function CanCapture(name, markedForCapture)
    return name == "PhotoSourcePlatform" or markedForCapture
end

function CanCut(name)
    return name == "PhotoCutWall"
end

function CanPlaceOver(name, willCut)
    -- The placement volume may pass through the puzzle's support decks.
    return willCut or name == "StartPlatform" or name == "DestinationPlatform"
end
