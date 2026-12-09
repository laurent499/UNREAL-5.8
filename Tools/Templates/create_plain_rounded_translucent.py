"""Cree (ou recree) M_PlainRoundedTranslucent : M_PlainRounded en mode translucide.

    UnrealEditor-Cmd.exe TrailSimulator.uproject -run=pythonscript -script="<chemin>/create_plain_rounded_translucent.py"

Editeur ferme (ou M_PlainRoundedTranslucent non ouvert). Sortie :
/Game/LTVContent/Materials/Masters/M_PlainRoundedTranslucent

Copie de M_PlainRounded (coins arrondis, biseau, memes primitive data 0-9). L'entree Opacity
recoit le meme produit que le masque d'opacite (primitive data 5 "Alpha" x masque des coins) :
l'alpha 5 devient une vraie opacite au lieu d'un seuil. Utilise par RoundedPanel::ApplyBkgOpacity
(fonds des checkpoints et POI GTWS / Generic) quand la couleur du template a une opacite
inferieure a 100 % ; les fonds opaques gardent M_PlainRounded (masque, moins couteux).
M_PlainRounded n'est pas modifie : relancer ce script apres une retouche de M_PlainRounded.
"""
import unreal

SRC = "/Game/LTVContent/Materials/Masters/M_PlainRounded"
DST = "/Game/LTVContent/Materials/Masters/M_PlainRoundedTranslucent"

mel = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary

if eal.does_asset_exist(DST):
    eal.delete_asset(DST)
mat = eal.duplicate_asset(SRC, DST)
if mat is None:
    raise RuntimeError("Duplication de %s impossible" % SRC)

mask = mel.get_material_property_input_node(mat, unreal.MaterialProperty.MP_OPACITY_MASK)
if mask is None:
    raise RuntimeError("Graphe de M_PlainRounded inattendu (masque d'opacite absent)")

mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
mel.connect_material_property(mask, "", unreal.MaterialProperty.MP_OPACITY)
# - vitesse ecrite pour la translucidite : evite la trainee TSR quand la camera bouge ;
# - CustomDepth ecrite (la ou l'opacite depasse le seuil du masque, 0,333) : M_RawText, dessine
#   apres le tonemapper, s'en sert pour se cacher derriere les panneaux plus proches. Sans elle,
#   les textes des panneaux eloignes passent a travers un fond translucide.
for prop in ("output_translucent_velocity", "allow_translucent_custom_depth_writes"):
    try:
        mat.set_editor_property(prop, True)
    except Exception as e:
        unreal.log_warning("%s non regle : %s" % (prop, e))

mel.recompile_material(mat)
eal.save_loaded_asset(mat)
unreal.log("M_PlainRoundedTranslucent cree")
