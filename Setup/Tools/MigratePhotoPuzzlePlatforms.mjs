import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const DEG_TO_RAD = Math.PI / 180.0;
const RAD_TO_DEG = 180.0 / Math.PI;
const EPSILON = 1e-6;

const BOX_ONLY_PROPERTY_KEYS = new Set([
	'BoxExtent',
	'ShapeColor',
	'bDrawOnlyIfSelected',
]);

const PLATFORM_ACTOR_MIGRATED_KEYS = [
	'bPhotoCaptureTarget',
	'DebugCutHalfExtent',
	'bDebugShowCavity',
];

function cloneJson(value) {
	return value === undefined ? undefined : JSON.parse(JSON.stringify(value));
}

function normalizeVec(vec, fallback = { X: 0, Y: 0, Z: 0 }) {
	return {
		X: Number.isFinite(vec?.X) ? vec.X : fallback.X,
		Y: Number.isFinite(vec?.Y) ? vec.Y : fallback.Y,
		Z: Number.isFinite(vec?.Z) ? vec.Z : fallback.Z,
	};
}

function normalizeRot(rot) {
	return {
		Pitch: Number.isFinite(rot?.Pitch) ? rot.Pitch : 0,
		Yaw: Number.isFinite(rot?.Yaw) ? rot.Yaw : 0,
		Roll: Number.isFinite(rot?.Roll) ? rot.Roll : 0,
	};
}

function isZeroVec(v, eps = EPSILON) {
	return Math.abs(v.X) <= eps && Math.abs(v.Y) <= eps && Math.abs(v.Z) <= eps;
}

function isOneVec(v, eps = EPSILON) {
	return Math.abs(v.X - 1) <= eps && Math.abs(v.Y - 1) <= eps && Math.abs(v.Z - 1) <= eps;
}

function isZeroRot(r, eps = EPSILON) {
	return Math.abs(r.Pitch) <= eps && Math.abs(r.Yaw) <= eps && Math.abs(r.Roll) <= eps;
}

function isIdentityTransform(t) {
	if (!t) return true;
	const loc = normalizeVec(t.Location, { X: 0, Y: 0, Z: 0 });
	const rot = normalizeRot(t.Rotation);
	const scale = normalizeVec(t.Scale, { X: 1, Y: 1, Z: 1 });
	return isZeroVec(loc) && isZeroRot(rot) && isOneVec(scale);
}

/**
 * Matches FRotator::Quaternion() + FQuat::MakeFromEuler(RRad, PRad, YRad) in Source/Runtime/Math/Rotator.cpp & Quat.cpp.
 */
export function rotatorToQuat(rot) {
	const pRad = (rot.Pitch || 0) * DEG_TO_RAD;
	const yRad = (rot.Yaw || 0) * DEG_TO_RAD;
	const rRad = (rot.Roll || 0) * DEG_TO_RAD;

	const hp = pRad * 0.5;
	const hy = yRad * 0.5;
	const hr = rRad * 0.5;

	const sp = Math.sin(hp);
	const cp = Math.cos(hp);
	const sy = Math.sin(hy);
	const cy = Math.cos(hy);
	const sr = Math.sin(hr);
	const cr = Math.cos(hr);

	return {
		X: sr * cp * cy - cr * sp * sy,
		Y: cr * sp * cy + sr * cp * sy,
		Z: cr * cp * sy - sr * sp * cy,
		W: cr * cp * cy + sr * sp * sy,
	};
}

/**
 * Matches FQuat::operator*(const FQuat&) in Source/Runtime/Math/Quat.cpp.
 */
export function multiplyQuat(a, b) {
	return {
		X: a.W * b.X + a.X * b.W + a.Y * b.Z - a.Z * b.Y,
		Y: a.W * b.Y - a.X * b.Z + a.Y * b.W + a.Z * b.X,
		Z: a.W * b.Z + a.X * b.Y - a.Y * b.X + a.Z * b.W,
		W: a.W * b.W - a.X * b.X - a.Y * b.Y - a.Z * b.Z,
	};
}

/**
 * Matches FQuat::ToFRotator() in Source/Runtime/Math/Quat.cpp.
 */
export function quatToRotator(q) {
	const sinPitch = 2.0 * (q.W * q.Y - q.Z * q.X);
	const clampedSinPitch = Math.max(-1.0, Math.min(1.0, sinPitch));
	const pitch = Math.atan2(
		clampedSinPitch,
		Math.hypot(2.0 * (q.W * q.X + q.Y * q.Z), 1.0 - 2.0 * (q.X * q.X + q.Y * q.Y)),
	);
	const bGimbalLock = Math.abs(clampedSinPitch) > 0.999999;
	const roll = bGimbalLock
		? 0.0
		: Math.atan2(2.0 * (q.W * q.X + q.Y * q.Z), 1.0 - 2.0 * (q.X * q.X + q.Y * q.Y));
	const yaw = bGimbalLock
		? Math.atan2(2.0 * q.Z * q.W, q.W * q.W - q.Z * q.Z)
		: Math.atan2(2.0 * (q.W * q.Z + q.X * q.Y), 1.0 - 2.0 * (q.Y * q.Y + q.Z * q.Z));

	const clean = (deg) => (Math.abs(deg) < 1e-6 ? 0 : deg);
	return {
		Pitch: clean(pitch * RAD_TO_DEG),
		Yaw: clean(yaw * RAD_TO_DEG),
		Roll: clean(roll * RAD_TO_DEG),
	};
}

/**
 * Matches FQuat::ToFMatrix() and FTransform::GetLocalMatrix() row-major transform in Source/Runtime/Math.
 */
function quatToMatrix3(q) {
	const xx = q.X * q.X;
	const yy = q.Y * q.Y;
	const zz = q.Z * q.Z;
	const xy = q.X * q.Y;
	const xz = q.X * q.Z;
	const yz = q.Y * q.Z;
	const wx = q.W * q.X;
	const wy = q.W * q.Y;
	const wz = q.W * q.Z;

	return [
		[1.0 - 2.0 * (yy + zz), 2.0 * (xy + wz), 2.0 * (xz - wy)],
		[2.0 * (xy - wz), 1.0 - 2.0 * (xx + zz), 2.0 * (yz + wx)],
		[2.0 * (xz + wy), 2.0 * (yz - wx), 1.0 - 2.0 * (xx + yy)],
	];
}

/**
 * Composes PlatformBox (parent) and PlatformMesh (child) transforms identically to
 * USceneComponent::GetWorldMatrix() in Source/Runtime/Components/SceneComponent.cpp.
 */
export function composePlatformTransform(boxTransform, meshTransform) {
	if (!meshTransform || isIdentityTransform(meshTransform)) {
		if (boxTransform) return cloneJson(boxTransform);
		return {
			Location: { X: 0, Y: 0, Z: 0 },
			Rotation: { Pitch: 0, Yaw: 0, Roll: 0 },
			Scale: { X: 1, Y: 1, Z: 1 },
		};
	}

	const boxLoc = normalizeVec(boxTransform?.Location, { X: 0, Y: 0, Z: 0 });
	const boxRot = normalizeRot(boxTransform?.Rotation);
	const boxScale = normalizeVec(boxTransform?.Scale, { X: 1, Y: 1, Z: 1 });

	const meshLoc = normalizeVec(meshTransform?.Location, { X: 0, Y: 0, Z: 0 });
	const meshRot = normalizeRot(meshTransform?.Rotation);
	const meshScale = normalizeVec(meshTransform?.Scale, { X: 1, Y: 1, Z: 1 });

	const boxQuat = rotatorToQuat(boxRot);
	const rotMat = quatToMatrix3(boxQuat);

	// FMatrix::TransformPosition for row-major FTransform::GetLocalMatrix()
	const row0 = [rotMat[0][0] * boxScale.X, rotMat[0][1] * boxScale.X, rotMat[0][2] * boxScale.X];
	const row1 = [rotMat[1][0] * boxScale.Y, rotMat[1][1] * boxScale.Y, rotMat[1][2] * boxScale.Y];
	const row2 = [rotMat[2][0] * boxScale.Z, rotMat[2][1] * boxScale.Z, rotMat[2][2] * boxScale.Z];

	const worldLocation = {
		X: meshLoc.X * row0[0] + meshLoc.Y * row1[0] + meshLoc.Z * row2[0] + boxLoc.X,
		Y: meshLoc.X * row0[1] + meshLoc.Y * row1[1] + meshLoc.Z * row2[1] + boxLoc.Y,
		Z: meshLoc.X * row0[2] + meshLoc.Y * row1[2] + meshLoc.Z * row2[2] + boxLoc.Z,
	};

	let worldRotation;
	if (isZeroRot(meshRot)) {
		worldRotation = cloneJson(boxTransform?.Rotation ?? boxRot);
	} else if (isZeroRot(boxRot)) {
		worldRotation = cloneJson(meshTransform?.Rotation ?? meshRot);
	} else {
		worldRotation = quatToRotator(multiplyQuat(boxQuat, rotatorToQuat(meshRot)));
	}

	const worldScale = {
		X: boxScale.X * meshScale.X,
		Y: boxScale.Y * meshScale.Y,
		Z: boxScale.Z * meshScale.Z,
	};

	return {
		Location: worldLocation,
		Rotation: worldRotation,
		Scale: worldScale,
	};
}

function buildMergedStaticMeshComponent(box, mesh) {
	const boxProps = box?.Properties ?? {};
	const meshProps = mesh?.Properties ?? {};

	const mergedProps = {};

	mergedProps.Transform = composePlatformTransform(boxProps.Transform, meshProps.Transform);
	mergedProps.Mobility = boxProps.Mobility !== undefined ? boxProps.Mobility : 'Static';

	if (boxProps.BodyInstance !== undefined) {
		const body = cloneJson(boxProps.BodyInstance);
		if (!body.CollisionProfileName) {
			body.CollisionProfileName = 'BlockAll';
		}
		mergedProps.BodyInstance = body;
	} else {
		mergedProps.BodyInstance = { CollisionProfileName: 'BlockAll' };
	}

	mergedProps.bGenerateOverlapEvents =
		boxProps.bGenerateOverlapEvents !== undefined ? boxProps.bGenerateOverlapEvents : false;

	if (boxProps.bUseDefaultCollision !== undefined) {
		mergedProps.bUseDefaultCollision = boxProps.bUseDefaultCollision;
	}
	if (boxProps.bBlockComponent !== undefined) {
		mergedProps.bBlockComponent = boxProps.bBlockComponent;
	}
	if (meshProps.StaticMesh !== undefined) {
		mergedProps.StaticMesh = meshProps.StaticMesh;
	}

	// Preserve hidden/invisible flags from either PlatformBox or PlatformMesh (e.g. *_TrunkCol).
	if (meshProps.bVisible === false || boxProps.bVisible === false) {
		mergedProps.bVisible = false;
	} else if (meshProps.bVisible !== undefined) {
		mergedProps.bVisible = meshProps.bVisible;
	} else if (boxProps.bVisible !== undefined) {
		mergedProps.bVisible = boxProps.bVisible;
	}

	if (meshProps.bHiddenInGame === true || boxProps.bHiddenInGame === true) {
		mergedProps.bHiddenInGame = true;
	} else if (meshProps.bHiddenInGame !== undefined) {
		mergedProps.bHiddenInGame = meshProps.bHiddenInGame;
	} else if (boxProps.bHiddenInGame !== undefined) {
		mergedProps.bHiddenInGame = boxProps.bHiddenInGame;
	}

	for (const key of ['bCastShadow', 'bReceiveShadow', 'bCanEverAffectNavigation', 'bUseTriangleMeshCollision']) {
		if (meshProps[key] !== undefined) {
			mergedProps[key] = meshProps[key];
		}
	}

	for (const key of ['bReceivesDecals', 'bAutoActivate']) {
		if (meshProps[key] !== undefined) {
			mergedProps[key] = meshProps[key];
		} else if (boxProps[key] !== undefined) {
			mergedProps[key] = boxProps[key];
		}
	}

	for (const key of Object.keys(mergedProps)) {
		if (BOX_ONLY_PROPERTY_KEYS.has(key)) {
			delete mergedProps[key];
		}
	}

	const comp = {
		Class: 'UStaticMeshComponent',
		Name: 'UStaticMeshComponent',
		DefaultSubobjectName: 'UStaticMeshComponent',
		Parent: '',
		Properties: mergedProps,
	};

	if (mesh && mesh.OverrideMaterials !== undefined) {
		comp.OverrideMaterials = cloneJson(mesh.OverrideMaterials);
	}

	return comp;
}

/**
 * Migrates all APhotoPuzzlePlatform actors in a parsed scene object in place.
 * Returns { migratedCount, migratedActorNames }.
 */
export function migrateSceneObject(sceneData) {
	const actors = sceneData?.World?.PersistentLevel?.Actors;
	if (!Array.isArray(actors)) {
		throw new Error('Invalid scene structure: missing World.PersistentLevel.Actors');
	}

	const migratedNames = new Set();
	for (const actor of actors) {
		if (actor?.Class !== 'APhotoPuzzlePlatform') continue;
		migratedNames.add(actor.Name);

		const props = actor.Properties ?? {};
		const origCaptureTarget = props.bPhotoCaptureTarget === true;
		const origDebugCutHalfExtent = props.DebugCutHalfExtent !== undefined ? cloneJson(props.DebugCutHalfExtent) : undefined;
		const origDebugShowCavity = props.bDebugShowCavity !== undefined ? props.bDebugShowCavity : undefined;

		if (actor.Properties) {
			for (const key of PLATFORM_ACTOR_MIGRATED_KEYS) {
				delete actor.Properties[key];
			}
		}

		actor.Class = 'AStaticMeshActor';
		if (Object.prototype.hasOwnProperty.call(actor, 'RootComponentName')) {
			actor.RootComponentName = 'UStaticMeshComponent';
		}

		const components = Array.isArray(actor.Components) ? actor.Components : [];
		const box = components.find((c) => c?.Class === 'UBoxComponent');
		const mesh = components.find((c) => c?.Class === 'UStaticMeshComponent');
		const extras = components
			.filter((c) => c !== box && c !== mesh)
			.map((c) => {
				const copy = cloneJson(c);
				if (copy.Parent === 'PlatformBox' || copy.Parent === 'PlatformMesh') {
					copy.Parent = 'UStaticMeshComponent';
				}
				return copy;
			});

		const mergedMeshComp = buildMergedStaticMeshComponent(box, mesh);

		const cuttableProps = {
			bCanBeCut: true,
			bCanBeCaptured: origCaptureTarget || actor.Name === 'PhotoSourcePlatform',
			CutMode: 'Auto',
		};
		if (origDebugCutHalfExtent !== undefined) {
			cuttableProps.DebugCutHalfExtent = origDebugCutHalfExtent;
		}
		if (origDebugShowCavity !== undefined) {
			cuttableProps.bDebugShowCavity = origDebugShowCavity;
		}

		const cuttableComp = {
			Class: 'UPhotoCuttableComponent',
			Name: 'PhotoCuttable',
			DefaultSubobjectName: '',
			Parent: '',
			Properties: cuttableProps,
		};

		actor.Components = [mergedMeshComp, ...extras, cuttableComp];
	}

	if (migratedNames.size > 0) {
		for (const actor of actors) {
			if (
				actor?.ParentActor &&
				migratedNames.has(actor.ParentActor) &&
				(actor.ParentComponent === 'PlatformBox' || actor.ParentComponent === 'PlatformMesh')
			) {
				actor.ParentComponent = 'UStaticMeshComponent';
			}
		}
	}

	return {
		migratedCount: migratedNames.size,
		migratedActorNames: [...migratedNames],
	};
}

function detectFormat(rawText) {
	const eol = rawText.includes('\r\n') ? '\r\n' : '\n';
	const match = rawText.match(/\r?\n([ \t]+)"/);
	const indent = match ? match[1] : '    ';
	const trailingNewline = rawText.endsWith('\n');
	return { eol, indent, trailingNewline };
}

function serializeWithFormat(data, fmt) {
	let text = JSON.stringify(data, null, fmt.indent);
	if (fmt.eol !== '\n') {
		text = text.replace(/\n/g, fmt.eol);
	}
	if (fmt.trailingNewline && !text.endsWith(fmt.eol)) {
		text += fmt.eol;
	}
	return text;
}

function collectSceneFiles(targets) {
	const results = [];
	for (const target of targets) {
		const resolved = path.resolve(target);
		const stat = fs.statSync(resolved);
		if (stat.isDirectory()) {
			const entries = fs.readdirSync(resolved, { withFileTypes: true });
			for (const entry of entries) {
				const full = path.join(resolved, entry.name);
				if (entry.isDirectory()) {
					results.push(...collectSceneFiles([full]));
				} else if (entry.isFile() && entry.name.toLowerCase().endsWith('.scene')) {
					results.push(full);
				}
			}
		} else if (stat.isFile()) {
			results.push(resolved);
		}
	}
	return results.sort();
}

function main() {
	const args = process.argv.slice(2);
	const dryRun = args.includes('--dry-run');
	const paths = args.filter((a) => !a.startsWith('--'));

	const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
	const defaultScenesDir = path.join(repoRoot, 'MyProject/Content/Scenes');
	const sceneFiles = collectSceneFiles(paths.length > 0 ? paths : [defaultScenesDir]);

	let totalScenesScanned = 0;
	let totalScenesMigrated = 0;
	let totalActorsMigrated = 0;

	for (const filePath of sceneFiles) {
		totalScenesScanned++;
		const rawText = fs.readFileSync(filePath, 'utf8');
		const fmt = detectFormat(rawText);
		const data = JSON.parse(rawText);
		const { migratedCount } = migrateSceneObject(data);

		const rel = path.relative(repoRoot, filePath) || filePath;
		if (migratedCount === 0) {
			console.log(`[SKIP] ${rel}: 0 APhotoPuzzlePlatform actors`);
			continue;
		}

		totalScenesMigrated++;
		totalActorsMigrated += migratedCount;

		if (!dryRun) {
			const output = serializeWithFormat(data, fmt);
			fs.writeFileSync(filePath, output, 'utf8');
		}
		console.log(`[${dryRun ? 'DRY-RUN' : 'MIGRATED'}] ${rel}: ${migratedCount} actors`);
	}

	console.log(
		`Summary: scanned=${totalScenesScanned}, migrated_scenes=${totalScenesMigrated}, migrated_actors=${totalActorsMigrated}`,
	);
}

const isMain = process.argv[1] && path.resolve(process.argv[1]) === path.resolve(fileURLToPath(import.meta.url));
if (isMain) {
	main();
}
