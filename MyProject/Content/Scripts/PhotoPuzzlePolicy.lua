function CanCapture(name, markedForCapture, isPlacedPhotoPiece)
    if isPlacedPhotoPiece then
        return true
    end
    return name == "PhotoSourcePlatform" or markedForCapture
end

function CanCut(name)
    return true
end
