"""Génère recomp/tools/auto_battle.txt (scénario réactif --auto) : titre -> nom -> tutoriel -> Combat Colosseum -> équipe -> premier combat."""
import os

L = []
def w(*a): L.append(" ".join(str(x) for x in a))

w("# Scénario réactif (--auto), généré par recomp/tools/gen_auto_battle.py : titre -> Nouvelle partie -> nom -> tutoriel -> Combat -> équipe -> combat.")
w("# Une étape attend une image (IMG : vignette de référence, recomp/tools/refs) et/ou un texte, puis joue des actions datées (voir hle_input.c).")
w("# Exécution : python recomp/tools/scn.py recomp/tools/auto_battle.txt IMAGES PAS PREMIERE")
w("# 1. Introduction, choix du mode, Nouvelle partie, fichier : clics A jusqu'au clavier de saisie du nom")
w("WAIT"); w("IMG recomp/tools/refs/clavier.bmp 14"); w("CLICK 150 8"); w("WPTR 0.0 -0.414"); w("TMO 8000")
w("# 2. Saisie du nom : touche A, première variante, Confirmer")
w("WAIT"); w("MIN 80")
for dt, a in ((0, "PTR -0.736 -0.206"), (40, "A 8"), (120, "PTR -0.566 -0.211"), (160, "A 8"), (280, "PTR 0.734 0.628"), (320, "A 40")): w(f"+{dt}", a)
w("# 3. Le nom vous convient-il : Oui")
w("WAIT"); w("IMG recomp/tools/refs/nom_confirme.bmp 14"); w("TMO 900"); w("+30 PTR -0.473 0.003"); w("+60 A 40")
w("# 4. Dialogues d'Anna (pointeur loin des boutons) jusqu'à l'étape « Stock » du tutoriel")
w("WAIT"); w("IMG recomp/tools/refs/stock_tuto.bmp 8"); w("CLICK 70 8"); w("WPTR -0.8 0.7"); w("OSC -0.5 0.75"); w("TMO 9000")
w("# 5. Tutoriel du menu : pointeur sur le bouton Stock puis sur chaque case, avec des clics réguliers")
slots = [(0.60, 0.29), (-0.106, -0.56), (0.306, -0.56), (-0.106, -0.17), (0.713, -0.56), (0.306, -0.17), (-0.106, 0.2), (0.306, 0.2)]
t = 0
for (x, y) in slots:
    w(f"+{t} PTR {x} {y}")
    for k in range(5): w(f"+{t + 20 + 60 * k} A 8")
    t += 340
w(f"+{t} PTR -0.8 0.7")
w("# 6. Fin du tutoriel : menu libre, puis case « Combat » (en haut à droite) et suite des menus jusqu'au choix de l'équipe")
w("WAIT"); w("IMG recomp/tools/refs/menu_libre.bmp 8"); w("CLICK 70 8"); w("WPTR -0.8 0.7"); w("OSC -0.5 0.75"); w("TMO 9000"); w("+30 PTR 0.713 -0.56"); w("+70 A 30")
w("WAIT"); w("IMG recomp/tools/refs/equipe.bmp 8"); w("CLICK 100 30"); w("WPTR 0.713 -0.56"); w("TMO 14000")
w("# 7. Choix de 3 Pokémon puis confirmation")
for dt, a in ((60, "PTR -0.70 -0.28"), (100, "A 30"), (300, "PTR -0.23 -0.28"), (340, "A 30"), (540, "PTR -0.70 0.09"), (580, "A 30"), (800, "PTR -0.74 0.75"), (840, "A 30"), (1100, "A 30")): w(f"+{dt}", a)
w("# 8. Combat : menu de commandes")
w("WAIT"); w("IMG recomp/tools/refs/combat_menu.bmp 8"); w("CLICK 150 30"); w("WPTR -0.70 0.09"); w("TMO 14000")
w("# 9. Fin d'un combat : « Passer au combat suivant ? ». Clics A espacés, pointeur sur « Suspendre », jusqu'à la boîte « Voulez-vous suspendre la partie »")
w("WAIT"); w("IMG recomp/tools/refs/suspendre_confirm.bmp 14"); w("CLICK 150 30"); w("WPTR 0.195 0.125"); w("TMO 30000")
w("# 10. Confirmation : clic sur « Oui » (écrit la sauvegarde)")
w("WAIT"); w("MIN 40"); w("+0 PTR -0.46 0.60"); w("+40 A 30")
w("# 11. Observation après l'écriture de la sauvegarde (pointeur loin des boutons)")
w("WAIT"); w("TMO 3000"); w("WPTR 0.0 -0.414")

open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "auto_save.txt"), "w", encoding="utf8").write("\n".join(L) + "\n")
print(len(L), "lignes")
