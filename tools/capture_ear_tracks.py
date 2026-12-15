"""Read-only HKX fixture capture for verify_ear_motion.cpp; no animation writes."""
import sys
from pathlib import Path
sys.path.insert(0, r'H:\CSVO\tools\DogAnimKit\scripts')
from hkxlib import load_anim, load_skeleton

base = Path(r'H:\CSVO\mods\Hjalti_CanineDrives_0.26.7')
husky = Path(r'H:\CSVO\mods\Hjalti Original Husky - Pass 102 PBR')
relative = Path('meshes/actors/canine/animations/OpenAnimationReplacer')
paths = {p.relative_to(base): p for p in (base/relative).rglob('*.hkx')}
paths.update({p.relative_to(husky): p for p in (husky/relative).rglob('*.hkx')})
skeleton = load_skeleton()
bones = {n: i for i,n in enumerate(skeleton.bones)}
out = Path(__file__).resolve().parents[1]/'build/ear-tracks.txt'
count = 0
with out.open('w') as stream:
    for rel,path in sorted(paths.items()):
        anim = load_anim(path)
        tracks = {bone: anim.tracks[i] for i,bone in enumerate(anim.track_to_bone_indices or range(len(anim.tracks)))}
        for side,letter in enumerate('LR'):
            dog = tracks.get(bones[f'Canine_{letter}Ear01'])
            wolf = tracks.get(bones[f'Canine_{letter}Ear_Wolf'])
            if dog is None or wolf is None:
                continue
            for frame in range(anim.num_frames):
                stream.write(' '.join(map(str,[side,*dog.rotations[frame],*wolf.rotations[frame]]))+'\n')
                count += 1
print(f'Captured {count} ear frames from {len(paths)} installed Hjalti animation paths to {out}')
