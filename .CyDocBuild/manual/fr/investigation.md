---
id: investigation
title: Enquêtes
description: Conserver documents et annotations dans un dossier, attribuer un texte et exporter le rapport d’expertise.
section: Guide utilisateur
parent: overview
order: 2
sourceRevision: 1
previous: analysis#explore
next: troubleshooting
---

## Le dossier {#case}

**Dossier** rassemble les documents d’une enquête. Chaque document conserve son chemin, son SHA-256 et un rôle : texte en question, auteur candidat, référence ou autre. À la réouverture d’un dossier, CyTextLab relit chaque fichier et l’indique **Vérifié**, **Modifié** ou **Introuvable**. Le dossier enregistre les chemins et les empreintes, jamais de copie des fichiers ; les textes collés y sont conservés.

Utilisez **Fichier → Enregistrer le dossier** (**Ctrl+Maj+S**) pour écrire un fichier `.cytextcase`. Déposez-le sur la fenêtre pour le rouvrir.

## Annoter une observation {#annotate}

Sélectionnez un passage dans la visionneuse, faites un clic droit puis choisissez **Annoter la sélection**. Indiquez un verdict (à vérifier, pertinent, faux positif) et rédigez votre observation. Les annotations apparaissent dans la visionneuse, dans le dossier et dans le rapport d’expertise.

## Attribuer un texte {#attribution}

Dans **Attribution d’auteur**, ajoutez des échantillons d’au moins deux auteurs candidats. Regroupez plusieurs échantillons sous le même nom d’auteur dans le dossier. CyTextLab compare le texte analysé à chaque candidat sur les mots les plus fréquents (Delta de Burrows) : plus la valeur est basse, plus le style est proche. Le classement est relatif : le véritable auteur peut être absent. Quelques milliers de mots par auteur donnent des résultats plus stables.

## Exporter le rapport d’expertise {#report}

**Ctrl+P** écrit un rapport HTML : le document examiné et ses propriétés, les observations, les résultats des vues lancées, les documents du dossier avec leur intégrité, et vos annotations. Ouvrez-le dans un navigateur et imprimez-le en PDF.
