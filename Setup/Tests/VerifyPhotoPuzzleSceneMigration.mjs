import fs from 'node:fs';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { composePlatformTransform } from '../Tools/MigratePhotoPuzzlePlatforms.mjs';

const BOX_ONLY_KEYS = ['BoxExtent', 'ShapeColor', 'bDrawOnlyIfSelected'];
const PLATFORM_ONLY_ACTOR_KEYS = ['bPhotoCaptureTarget', 'DebugCutHalfExtent', 'bDebugShowCavity'];

function canonicalize(value) {
	if (Array.isArray(value)) {
		return value.map(canonicalize);
	}
	if (value && typeof value === 'object') {
		const sorted = {};
		for (const key of Object.keys(value).sort()) {
			if (value[key] !== undefined) {
				sorted[key] = canonicalize(value[key]);
			}
		}
		return sorted;
	}
	return value;
}

function deepEqual(a, b) {
	return JSON.stringify(canonicalize(a)) === JSON.stringify(canonicalize(b));
}

function approxEqual(a, b, tol = 1e-4) {
	return Math.abs((a ?? 0) - (b ?? 0)) <= tol;
}

function vecApproxEqual(a, b, tol = 1e-4, def = { X: 0, Y: 0, Z: 0 }) {
	const ax = a?.X ?? def.X;
	const ay = a?.Y ?? def.Y;
	const az = a?.Z ?? def.Z;
	const bx = b?.X ?? def.X;
	const by = b?.Y ?? def.Y;
	const bz = b?.Z ?? def.Z;
	return approxEqual(ax, bx, tol) && approxEqual(ay, by, tol) && approxEqual(az, bz, tol);
}

function rotApproxEqual(a, b, tol = 1e-4) {
	return (
		approxEqual(a?.Pitch ?? 0, b?.Pitch ?? 0, tol) &&
		approxEqual(a?.Yaw ?? 0, b?.Yaw ?? 0, tol) &&
		approxEqual(a?.Roll ?? 0, b?.Roll ?? 0, tol)
	);
}

function collectSceneFiles(dirOrFile) {
	const resolved = path.resolve(dirOrFile);
	const stat = fs.statSync(resolved);
	if (stat.isFile()) return [resolved];
	const out = [];
	for (const entry of fs.readdirSync(resolved, { withFileTypes: true })) {
		const full = path.join(resolved, entry.name);
		if (entry.isDirectory()) {
			out.push(...collectSceneFiles(full));
		} else if (entry.isFile() && entry.name.toLowerCase().endsWith('.scene')) {
			out.push(full);
		}
	}
	return out.sort();
}

function tryReadGitFile(repoRoot, ref, filePath) {
	if (!ref) return null;
	const rel = path.relative(repoRoot, filePath).replace(/\\/g, '/');
	if (rel.startsWith('..')) return null;
	try {
		return execFileSync('git', ['show', `${ref}:${rel}`], {
			cwd: repoRoot,
			encoding: 'utf8',
			stdio: ['ignore', 'pipe', 'pipe'],
			maxBuffer: 64 * 1024 * 1024,
		});
	} catch {
		return null;
	}
}

function checkStructuralInvariants(sceneName, actors, errors) {
	let platformCount = 0;
	let cuttableActorCount = 0;

	for (const actor of actors) {
		if (actor?.Class === 'APhotoPuzzlePlatform') {
			platformCount++;
			errors.push(`${sceneName}: residual APhotoPuzzlePlatform actor '${actor.Name}'`);
			continue;
		}

		const comps = Array.isArray(actor.Components) ? actor.Components : [];
		const cuttables = comps.filter((c) => c?.Class === 'UPhotoCuttableComponent');
		if (cuttables.length === 0) continue;

		cuttableActorCount++;
		const prefix = `${sceneName} [${actor.Name}]`;

		if (actor.Class !== 'AStaticMeshActor') {
			errors.push(`${prefix}: expected Class 'AStaticMeshActor', got '${actor.Class}'`);
		}
		if (Object.prototype.hasOwnProperty.call(actor, 'RootComponentName') && actor.RootComponentName !== 'UStaticMeshComponent') {
			errors.push(`${prefix}: expected RootComponentName 'UStaticMeshComponent', got '${actor.RootComponentName}'`);
		}
		for (const badKey of PLATFORM_ONLY_ACTOR_KEYS) {
			if (actor.Properties && Object.prototype.hasOwnProperty.call(actor.Properties, badKey)) {
				errors.push(`${prefix}: actor.Properties still contains legacy key '${badKey}'`);
			}
		}

		const boxes = comps.filter((c) => c?.Class === 'UBoxComponent');
		if (boxes.length > 0) {
			errors.push(`${prefix}: still contains ${boxes.length} UBoxComponent(s)`);
		}

		const meshes = comps.filter((c) => c?.Class === 'UStaticMeshComponent');
		if (meshes.length !== 1) {
			errors.push(`${prefix}: expected exactly 1 UStaticMeshComponent, got ${meshes.length}`);
		} else {
			const mesh = meshes[0];
			if (mesh.Name !== 'UStaticMeshComponent') {
				errors.push(`${prefix}: mesh Name expected 'UStaticMeshComponent', got '${mesh.Name}'`);
			}
			if (mesh.DefaultSubobjectName !== 'UStaticMeshComponent') {
				errors.push(`${prefix}: mesh DefaultSubobjectName expected 'UStaticMeshComponent', got '${mesh.DefaultSubobjectName}'`);
			}
			if ((mesh.Parent ?? '') !== '') {
				errors.push(`${prefix}: mesh Parent expected '', got '${mesh.Parent}'`);
			}
			const mp = mesh.Properties ?? {};
			if (mp.Mobility === undefined) {
				errors.push(`${prefix}: mesh Properties.Mobility must be explicitly present`);
			}
			if (!mp.BodyInstance || !mp.BodyInstance.CollisionProfileName) {
				errors.push(`${prefix}: mesh Properties.BodyInstance.CollisionProfileName must be explicitly present`);
			}
			if (typeof mp.bGenerateOverlapEvents !== 'boolean') {
				errors.push(`${prefix}: mesh Properties.bGenerateOverlapEvents must be explicitly boolean`);
			}
			for (const boxKey of BOX_ONLY_KEYS) {
				if (Object.prototype.hasOwnProperty.call(mp, boxKey)) {
					errors.push(`${prefix}: mesh Properties still contains UBoxComponent-only key '${boxKey}'`);
				}
			}
		}

		if (cuttables.length !== 1) {
			errors.push(`${prefix}: expected exactly 1 UPhotoCuttableComponent, got ${cuttables.length}`);
		} else {
			const cp = cuttables[0].Properties ?? {};
			if (typeof cp.bCanBeCut !== 'boolean') {
				errors.push(`${prefix}: PhotoCuttable.bCanBeCut must be boolean`);
			}
			if (typeof cp.bCanBeCaptured !== 'boolean') {
				errors.push(`${prefix}: PhotoCuttable.bCanBeCaptured must be boolean`);
			}
		}
	}

	return { platformCount, cuttableActorCount };
}

function checkBaselineLossless(sceneName, actors, baselineActors, errors) {
	if (actors.length !== baselineActors.length) {
		errors.push(`${sceneName}: actor count mismatch (current=${actors.length}, baseline=${baselineActors.length})`);
		return 0;
	}

	let verifiedFromBaseline = 0;
	for (let i = 0; i < actors.length; i++) {
		const cur = actors[i];
		const base = baselineActors[i];
		const prefix = `${sceneName} [${cur?.Name ?? i}]`;

		if (cur?.Name !== base?.Name) {
			errors.push(`${prefix}: actor order/name mismatch (expected '${base?.Name}')`);
			continue;
		}

		if (base.Class !== 'APhotoPuzzlePlatform') {
			if (!deepEqual(cur, base)) {
				errors.push(`${prefix}: non-APhotoPuzzlePlatform actor (${base.Class}) was unexpectedly modified`);
			}
			continue;
		}

		verifiedFromBaseline++;
		const baseBox = (base.Components ?? []).find((c) => c?.Class === 'UBoxComponent');
		const baseMesh = (base.Components ?? []).find((c) => c?.Class === 'UStaticMeshComponent');
		const baseExtras = (base.Components ?? []).filter((c) => c !== baseBox && c !== baseMesh);

		const curMesh = (cur.Components ?? []).find((c) => c?.Class === 'UStaticMeshComponent');
		const curCuttable = (cur.Components ?? []).find((c) => c?.Class === 'UPhotoCuttableComponent');
		const curExtras = (cur.Components ?? []).filter((c) => c !== curMesh && c !== curCuttable);

		if (!curMesh || !curCuttable) {
			errors.push(`${prefix}: missing UStaticMeshComponent or UPhotoCuttableComponent`);
			continue;
		}

		// 1. Transform
		const expectedTransform = composePlatformTransform(baseBox?.Properties?.Transform, baseMesh?.Properties?.Transform);
		const curTransform = curMesh.Properties?.Transform;
		if (
			!vecApproxEqual(curTransform?.Location, expectedTransform.Location, 1e-4, { X: 0, Y: 0, Z: 0 }) ||
			!rotApproxEqual(curTransform?.Rotation, expectedTransform.Rotation, 1e-4) ||
			!vecApproxEqual(curTransform?.Scale, expectedTransform.Scale, 1e-4, { X: 1, Y: 1, Z: 1 })
		) {
			errors.push(
				`${prefix}: transform mismatch. expected=${JSON.stringify(expectedTransform)}, actual=${JSON.stringify(curTransform)}`,
			);
		}

		// 2. Mobility & Collision & Overlap & Physics
		const expectedMobility = baseBox?.Properties?.Mobility ?? 'Static';
		if (curMesh.Properties?.Mobility !== expectedMobility) {
			errors.push(`${prefix}: Mobility mismatch (expected '${expectedMobility}', got '${curMesh.Properties?.Mobility}')`);
		}

		const expectedBody = baseBox?.Properties?.BodyInstance
			? {
					...baseBox.Properties.BodyInstance,
					CollisionProfileName: baseBox.Properties.BodyInstance.CollisionProfileName || 'BlockAll',
				}
			: { CollisionProfileName: 'BlockAll' };
		if (!deepEqual(curMesh.Properties?.BodyInstance, expectedBody)) {
			errors.push(`${prefix}: BodyInstance mismatch`);
		}

		const expectedOverlap = baseBox?.Properties?.bGenerateOverlapEvents ?? false;
		if (curMesh.Properties?.bGenerateOverlapEvents !== expectedOverlap) {
			errors.push(
				`${prefix}: bGenerateOverlapEvents mismatch (expected ${expectedOverlap}, got ${curMesh.Properties?.bGenerateOverlapEvents})`,
			);
		}

		// 3. Mesh & Materials
		const expectedStaticMesh = baseMesh?.Properties?.StaticMesh;
		if (expectedStaticMesh !== undefined) {
			if (curMesh.Properties?.StaticMesh !== expectedStaticMesh) {
				errors.push(
					`${prefix}: StaticMesh mismatch (expected '${expectedStaticMesh}', got '${curMesh.Properties?.StaticMesh}')`,
				);
			}
		} else if (curMesh.Properties?.StaticMesh !== undefined && curMesh.Properties?.StaticMesh !== 'Cube') {
			errors.push(`${prefix}: unexpected StaticMesh '${curMesh.Properties?.StaticMesh}'`);
		}

		if (!deepEqual(curMesh.OverrideMaterials, baseMesh?.OverrideMaterials)) {
			errors.push(`${prefix}: OverrideMaterials mismatch`);
		}

		// 4. Visibility & Hidden flags
		if (baseMesh?.Properties?.bVisible === false || baseBox?.Properties?.bVisible === false) {
			if (curMesh.Properties?.bVisible !== false) {
				errors.push(`${prefix}: expected bVisible=false to be preserved`);
			}
		}
		if (baseMesh?.Properties?.bHiddenInGame === true || baseBox?.Properties?.bHiddenInGame === true) {
			if (curMesh.Properties?.bHiddenInGame !== true) {
				errors.push(`${prefix}: expected bHiddenInGame=true to be preserved`);
			}
		}

		// 5. Cuttable properties
		const cp = curCuttable.Properties ?? {};
		if (cp.bCanBeCut !== true) {
			errors.push(`${prefix}: expected bCanBeCut=true, got ${cp.bCanBeCut}`);
		}
		const expectedCaptured = base.Properties?.bPhotoCaptureTarget === true || base.Name === 'PhotoSourcePlatform';
		if (cp.bCanBeCaptured !== expectedCaptured) {
			errors.push(`${prefix}: expected bCanBeCaptured=${expectedCaptured}, got ${cp.bCanBeCaptured}`);
		}
		if (!deepEqual(cp.DebugCutHalfExtent, base.Properties?.DebugCutHalfExtent)) {
			errors.push(`${prefix}: DebugCutHalfExtent mismatch`);
		}
		if (cp.bDebugShowCavity !== base.Properties?.bDebugShowCavity) {
			errors.push(`${prefix}: bDebugShowCavity mismatch`);
		}

		// 6. Extra components (e.g. UPhotoProtectionComponent)
		const expectedExtras = baseExtras.map((c) => {
			const copy = JSON.parse(JSON.stringify(c));
			if (copy.Parent === 'PlatformBox' || copy.Parent === 'PlatformMesh') {
				copy.Parent = 'UStaticMeshComponent';
			}
			return copy;
		});
		if (!deepEqual(curExtras, expectedExtras)) {
			errors.push(`${prefix}: extra components mismatch`);
		}
	}

	return verifiedFromBaseline;
}

function checkDomainRegressions(sceneMap, errors) {
	const findActor = (sceneFile, actorName) => {
		const actors = sceneMap.get(sceneFile);
		if (!actors) return null;
		return actors.find((a) => a.Name === actorName) ?? null;
	};
	const getComp = (actor, cls) => (actor?.Components ?? []).find((c) => c?.Class === cls) ?? null;

	// 1. PhotoPuzzleTest.scene: PhotoSourcePlatform -> bCanBeCaptured = true
	if (sceneMap.has('PhotoPuzzleTest.scene')) {
		const psp = findActor('PhotoPuzzleTest.scene', 'PhotoSourcePlatform');
		const cut = getComp(psp, 'UPhotoCuttableComponent');
		if (!psp || !cut || cut.Properties?.bCanBeCaptured !== true) {
			errors.push('PhotoPuzzleTest.scene: PhotoSourcePlatform must have UPhotoCuttableComponent.bCanBeCaptured === true');
		}
	}

	// 2. PhotoVolumeDifferenceTest.scene: DebugCutHalfExtent & bDebugShowCavity
	if (sceneMap.has('PhotoVolumeDifferenceTest.scene')) {
		const expectedDebug = [
			['ThroughCutWall', { X: 60, Y: 20, Z: 44 }, false],
			['ClosedCavityBlock', { X: 26, Y: 28, Z: 28 }, true],
			['CutFloor', { X: 20, Y: 60, Z: 60 }, false],
			['FullyRemovedBlock', { X: 60, Y: 60, Z: 60 }, false],
		];
		for (const [name, extent, showCavity] of expectedDebug) {
			const actor = findActor('PhotoVolumeDifferenceTest.scene', name);
			const cut = getComp(actor, 'UPhotoCuttableComponent');
			if (!cut || !vecApproxEqual(cut.Properties?.DebugCutHalfExtent, extent, 1e-4)) {
				errors.push(`PhotoVolumeDifferenceTest.scene [${name}]: DebugCutHalfExtent mismatch`);
			}
			if (Boolean(cut?.Properties?.bDebugShowCavity) !== showCavity) {
				errors.push(`PhotoVolumeDifferenceTest.scene [${name}]: bDebugShowCavity expected ${showCavity}`);
			}
		}
	}

	// 3. ConcaveMeshSliceTest.scene: non-identity transforms & movable physics
	if (sceneMap.has('ConcaveMeshSliceTest.scene')) {
		const tv = findActor('ConcaveMeshSliceTest.scene', 'ImportedTV_Static');
		const tvMesh = getComp(tv, 'UStaticMeshComponent');
		if (!tvMesh || !vecApproxEqual(tvMesh.Properties?.Transform?.Scale, { X: 2, Y: 2, Z: 2 }, 1e-4)) {
			errors.push('ConcaveMeshSliceTest.scene [ImportedTV_Static]: expected Scale (2, 2, 2)');
		}

		const books = findActor('ConcaveMeshSliceTest.scene', 'ImportedBooks_Movable');
		const booksMesh = getComp(books, 'UStaticMeshComponent');
		if (!booksMesh) {
			errors.push('ConcaveMeshSliceTest.scene [ImportedBooks_Movable]: missing UStaticMeshComponent');
		} else {
			const bp = booksMesh.Properties ?? {};
			if (!vecApproxEqual(bp.Transform?.Location, { X: 700, Y: 200, Z: 42 }, 1e-4)) {
				errors.push('ConcaveMeshSliceTest.scene [ImportedBooks_Movable]: expected Location (700, 200, 42)');
			}
			if (!rotApproxEqual(bp.Transform?.Rotation, { Pitch: 0, Yaw: 30, Roll: 0 }, 1e-4)) {
				errors.push('ConcaveMeshSliceTest.scene [ImportedBooks_Movable]: expected Rotation (0, 30, 0)');
			}
			if (!vecApproxEqual(bp.Transform?.Scale, { X: 1.8, Y: 1.8, Z: 1.8 }, 1e-4)) {
				errors.push('ConcaveMeshSliceTest.scene [ImportedBooks_Movable]: expected Scale (1.8, 1.8, 1.8)');
			}
			if (bp.Mobility !== 'Movable') {
				errors.push('ConcaveMeshSliceTest.scene [ImportedBooks_Movable]: expected Mobility Movable');
			}
			if (bp.BodyInstance?.bSimulatePhysics !== true || bp.BodyInstance?.MassInKgOverride !== 5 || bp.BodyInstance?.CollisionProfileName !== 'BlockAll') {
				errors.push('ConcaveMeshSliceTest.scene [ImportedBooks_Movable]: expected bSimulatePhysics=true, MassInKgOverride=5, CollisionProfileName=BlockAll');
			}
		}
	}

	// 4. VF_00_PrologueHub.scene: RewindBridge & *_TrunkCol
	if (sceneMap.has('VF_00_PrologueHub.scene')) {
		const stageSettings = findActor('VF_00_PrologueHub.scene', 'StageSettings');
		if (
			stageSettings?.Properties?.RewindBridgePartPrefix !== 'Bridge_South_' ||
			stageSettings?.Properties?.RewindBridgeTriggerPlank !== 'Bridge_South_P6'
		) {
			errors.push('VF_00_PrologueHub.scene: StageSettings RewindBridge properties mismatch');
		}

		const actors = sceneMap.get('VF_00_PrologueHub.scene');
		const bridgeActors = actors.filter((a) => a.Name.startsWith('Bridge_South_'));
		if (bridgeActors.length !== 14) {
			errors.push(`VF_00_PrologueHub.scene: expected 14 Bridge_South_* actors, got ${bridgeActors.length}`);
		}
		for (const ba of bridgeActors) {
			if (ba.Class !== 'AStaticMeshActor' || !getComp(ba, 'UPhotoCuttableComponent')) {
				errors.push(`VF_00_PrologueHub.scene [${ba.Name}]: must be AStaticMeshActor + UPhotoCuttableComponent`);
			}
		}

		const p6 = findActor('VF_00_PrologueHub.scene', 'Bridge_South_P6');
		const p6Mesh = getComp(p6, 'UStaticMeshComponent');
		if (
			!p6Mesh ||
			!vecApproxEqual(p6Mesh.Properties?.Transform?.Location, { X: -510, Y: -40.016, Z: 15 }, 1e-3) ||
			!rotApproxEqual(p6Mesh.Properties?.Transform?.Rotation, { Pitch: 0, Yaw: 3, Roll: 0 }, 1e-4) ||
			!vecApproxEqual(p6Mesh.Properties?.Transform?.Scale, { X: 0.354545, Y: 0.7544, Z: 0.14 }, 1e-4)
		) {
			errors.push('VF_00_PrologueHub.scene [Bridge_South_P6]: combined Transform mismatch');
		}

		const p6Split = findActor('VF_00_PrologueHub.scene', 'Bridge_South_P6_Split');
		const p6SplitMesh = getComp(p6Split, 'UStaticMeshComponent');
		if (p6SplitMesh?.Properties?.BodyInstance?.CollisionProfileName !== 'NoCollision') {
			errors.push('VF_00_PrologueHub.scene [Bridge_South_P6_Split]: expected CollisionProfileName NoCollision');
		}

		const trunkCols = [
			'Spawn_PlanterROak_TrunkCol',
			'ExitGarden_Canopy_TrunkCol',
			'Pit_OakSE_TrunkCol',
			'Pit_OakNE_TrunkCol',
			'Pit_OakNW_TrunkCol',
			'WGar_Oak_TrunkCol',
		];
		for (const colName of trunkCols) {
			const actor = findActor('VF_00_PrologueHub.scene', colName);
			const mesh = getComp(actor, 'UStaticMeshComponent');
			if (!mesh || mesh.Properties?.bVisible !== false) {
				errors.push(`VF_00_PrologueHub.scene [${colName}]: expected bVisible === false`);
			}
		}
	}

	// 5. Protected walls retain UPhotoProtectionComponent
	const protectedWalls = [
		['Stage3_ProtectedSlice.scene', 'S3_ProtectedWallL'],
		['Stage3_ProtectedSlice.scene', 'S3_ProtectedWallR'],
		['VF_04_HubCopier.scene', 'V4_ProtWallL'],
		['VF_04_HubCopier.scene', 'V4_ProtWallR'],
		['VF_06_Ch3InstantCamFinale.scene', 'V6_DoorFlankL'],
		['VF_06_Ch3InstantCamFinale.scene', 'V6_DoorFlankR'],
	];
	for (const [sceneFile, wallName] of protectedWalls) {
		if (!sceneMap.has(sceneFile)) continue;
		const actor = findActor(sceneFile, wallName);
		if (!actor || !getComp(actor, 'UPhotoProtectionComponent')) {
			errors.push(`${sceneFile} [${wallName}]: missing UPhotoProtectionComponent`);
		}
	}
}

function parseArgs(argv) {
	const opts = {
		dir: null,
		scenes: [],
		baselineRef: 'HEAD',
	};
	for (let i = 0; i < argv.length; i++) {
		const arg = argv[i];
		if (arg === '--dir' && i + 1 < argv.length) {
			opts.dir = argv[++i];
		} else if (arg === '--scene' && i + 1 < argv.length) {
			opts.scenes.push(argv[++i]);
		} else if (arg === '--baseline-ref' && i + 1 < argv.length) {
			opts.baselineRef = argv[++i];
		} else if (arg === '--no-baseline') {
			opts.baselineRef = null;
		} else if (!arg.startsWith('--')) {
			opts.scenes.push(arg);
		}
	}
	return opts;
}

function main() {
	const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
	const opts = parseArgs(process.argv.slice(2));

	let files = [];
	if (opts.scenes.length > 0) {
		for (const s of opts.scenes) {
			files.push(...collectSceneFiles(s));
		}
	} else {
		const targetDir = opts.dir ? path.resolve(opts.dir) : path.join(repoRoot, 'MyProject/Content/Scenes');
		files = collectSceneFiles(targetDir);
	}

	if (files.length === 0) {
		console.error('No .scene files found to verify.');
		process.exit(1);
	}

	const errors = [];
	const sceneMap = new Map();
	let totalPlatformsRemaining = 0;
	let totalCuttableActors = 0;
	let totalBaselineVerified = 0;

	for (const filePath of files) {
		const sceneName = path.basename(filePath);
		let parsed;
		try {
			parsed = JSON.parse(fs.readFileSync(filePath, 'utf8'));
		} catch (err) {
			errors.push(`${sceneName}: JSON parse failed (${err.message})`);
			continue;
		}

		const actors = parsed?.World?.PersistentLevel?.Actors;
		if (!Array.isArray(actors)) {
			errors.push(`${sceneName}: missing World.PersistentLevel.Actors array`);
			continue;
		}

		sceneMap.set(sceneName, actors);
		const { platformCount, cuttableActorCount } = checkStructuralInvariants(sceneName, actors, errors);
		totalPlatformsRemaining += platformCount;
		totalCuttableActors += cuttableActorCount;

		const baselineRaw = tryReadGitFile(repoRoot, opts.baselineRef, filePath);
		if (baselineRaw) {
			const baselineParsed = JSON.parse(baselineRaw);
			const baselineActors = baselineParsed?.World?.PersistentLevel?.Actors ?? [];
			const hadBaselinePlatforms = baselineActors.some((a) => a?.Class === 'APhotoPuzzlePlatform');
			if (hadBaselinePlatforms) {
				totalBaselineVerified += checkBaselineLossless(sceneName, actors, baselineActors, errors);
			} else {
				for (let i = 0; i < actors.length; i++) {
					if (!deepEqual(actors[i], baselineActors[i])) {
						errors.push(`${sceneName}: scene with 0 baseline platforms was modified`);
						break;
					}
				}
			}
		}
	}

	checkDomainRegressions(sceneMap, errors);

	if (errors.length > 0) {
		console.error(`FAILED (${errors.length} error(s)):`);
		for (const err of errors) {
			console.error(`  - ${err}`);
		}
		process.exit(1);
	}

	console.log(
		`PASSED: scenes=${files.length}, remaining_APhotoPuzzlePlatform=${totalPlatformsRemaining}, cuttable_actors=${totalCuttableActors}, baseline_verified=${totalBaselineVerified}`,
	);
}

main();
