// Read the engine's baked world geometry, not approximate minimap pixels.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { fileURLToPath } from 'node:url';
const root=path.resolve(path.dirname(fileURLToPath(import.meta.url)),'../..');
const binary=fs.readFileSync(path.join(root,'MyProject/Content/FBX/Rift/Rift_Static.fbx.bin'));
let offset=0;
const uint=()=>{const value=binary.readUInt32LE(offset);offset+=4;return value;};
const string=()=>{const length=uint();const value=binary.toString('utf8',offset,offset+length);offset+=length;return value;};
if(uint()!==0x58424648 || uint()!==6 || uint()!==1)throw Error('Expected version 6 static HFBX bake');
uint();uint();string();offset+=16;
const vertexCount=uint(),vertexOffset=offset;offset+=vertexCount*64;
const indexCount=uint(),indexOffset=offset;offset+=indexCount*4;
const sectionCount=uint(),sections=[];
for(let i=0;i<sectionCount;i++)sections.push({index:i,start:uint(),count:uint(),slot:uint()});
const materialCount=uint(),materials=[];
for(let i=0;i<materialCount;i++){materials.push(string());offset+=16;string();string();}
for(const section of sections){
    section.material=materials[section.slot];section.min=[Infinity,Infinity,Infinity];section.max=[-Infinity,-Infinity,-Infinity];
    for(let i=0;i<section.count;i++){
        const vertex=binary.readUInt32LE(indexOffset+(section.start+i)*4);
        for(let axis=0;axis<3;axis++){
            const value=binary.readFloatLE(vertexOffset+vertex*64+axis*4);
            section.min[axis]=Math.min(section.min[axis],value);section.max[axis]=Math.max(section.max[axis],value);
        }
    }
    section.center=section.min.map((v,i)=>(v+section.max[i])/2);
}
const nexusSection={Blue:sections.find(s=>s.material==='材质.11'),Red:sections.find(s=>s.material==='材质.10')};
if(!nexusSection.Blue || !nexusSection.Red)throw Error('Nexus sections not found');
const vector=v=>`FVector(${v.map(n=>n.toFixed(2)).join(', ')})`;
function fields(s){
    return `Location=${vector([s.center[0],s.center[1],-8])}, Radius=${(Math.max(s.max[0]-s.min[0],s.max[1]-s.min[1])/2).toFixed(2)}, BoundsMin=${vector(s.min)}, BoundsMax=${vector(s.max)}`;
}
const towers=[];
for(const team of ['Blue','Red']){
    const candidates=sections.filter(s=>s.material===(team==='Blue'?'材质.9':'材质.13') && s.max[2]-s.min[2]>1800 && s.max[2]-s.min[2]<2400);
    if(candidates.length!==9)throw Error(`Expected nine ${team} towers, found ${candidates.length}`);
    for(const lane of ['Mid','Top','Bot']){
        const selected=candidates.filter(s=>Math.abs(s.center[0]-s.center[1])<2300?lane==='Mid':(s.center[0]>s.center[1]?lane==='Top':lane==='Bot'));
        selected.sort((a,b)=>Math.hypot(b.center[0]-nexusSection[team].center[0],b.center[1]-nexusSection[team].center[1])-Math.hypot(a.center[0]-nexusSection[team].center[0],a.center[1]-nexusSection[team].center[1]));
        if(selected.length!==3)throw Error(`Expected three towers in ${team} ${lane}`);
        selected.forEach((s,i)=>towers.push({...s,team,lane,tier:i+1}));
    }
}
// Keep the two outer mid towers first for existing callers that choose the first tower of a team.
towers.sort((a,b)=>(a.lane==='Mid'&&a.tier===1?0:1)-(b.lane==='Mid'&&b.tier===1?0:1));
const lines=[`-- Generated from Rift_Static.fbx.bin; SHA256 ${crypto.createHash('sha256').update(binary).digest('hex')}`,'return {','    Turrets = {'];
for(const t of towers)lines.push(`        { Team="${t.team}", Lane="${t.lane}", Tier=${t.tier}, ${fields(t)} },`);
lines.push('    },','    Nexuses = {');
for(const team of ['Blue','Red'])lines.push(`        ${team} = { ${fields(nexusSection[team])} },`);
lines.push('    },','}');
fs.writeFileSync(path.join(root,'MyProject/Content/Scripts/GarenDemoStructures.lua'),lines.join('\n')+'\n');
console.log(`Extracted ${towers.length} tower positions and two nexuses from the baked map.`);
