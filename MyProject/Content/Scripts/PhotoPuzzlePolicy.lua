function CanCapture(name, markedForCapture, isPlacedPhotoPiece)
    if isPlacedPhotoPiece then
        return true
    end
    return name == "PhotoSourcePlatform" or markedForCapture
end

-- 사진을 놓을 때 무엇을 자를지는 코드에서 정한다: 덮어쓰기 면역(UPhotoProtectionComponent)만 빼고
-- 사진 볼륨에 걸치는 발판은 전부 잘린다 (PhotoPuzzle.cpp FindCutTargets)
