---
id: models
title: Installation des modèles
description: Installer un détecteur, reprendre un transfert et choisir le cache de téléchargement.
section: Guide utilisateur
parent: overview
order: 3
sourceRevision: 2
---

## Installer un détecteur {#install}

Ouvrez **Modèles → Gérer les modèles de détection**, choisissez **Télécharger ou reprendre** pour ALMAnaCH ou DetectRL-X, puis attendez la vérification. Les poids et le tokenizer occupent environ 1,12 Go par modèle. Les deux modèles s’installent séparément. [Fiche ALMAnaCH](https://huggingface.co/almanach/xlmr-chatgptdetect-noisy) · [Fiche DetectRL-X](https://huggingface.co/WUJUNCHAO/DetectRL-X-XLM-RoBERTa-Detector-All)

Les modèles installés se trouvent dans `data/models/`, à la racine de l’application. Les deux exécutables acceptent `--model-cache DIR` pour utiliser temporairement un autre dossier. Le panneau nécessite le moteur XLM-R. L’installation nécessite la prise en charge des téléchargements HTTPS.

## Choisir le cache de téléchargement {#storage}

Ouvrez **Modèles → Stockage de l’installation**. Choisissez **Local à CyTextLab** pour utiliser `runtime/download-cache/`, ou sélectionnez **Dossier partagé** et indiquez un emplacement. Enregistrez puis relancez l’application. Ce choix s’applique au cache de téléchargement. Les poids installés restent dans `data/models/`.

Utilisez **Mettre en pause** pendant le transfert. **Télécharger ou reprendre** réutilise les fichiers partiels compatibles dans le même cache. L’installation vérifie la taille et l’empreinte SHA-256 attendues avant de rendre la révision disponible.

## Interpréter une détection {#interpret}

Après l’analyse, ouvrez **Signaux IA** et lancez un détecteur, ou **Lancer tous les détecteurs**. Le résultat contient la révision du modèle, le score, le seuil et le nombre de mots évalués. Les outils s’abstiennent sous 50 mots et découpent les textes longs en fenêtres. Examinez chaque score avec la source et son contexte. Les faux positifs et les détections manquées varient selon le corpus et le seuil.
