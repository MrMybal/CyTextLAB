---
id: models
title: Installation des modèles
description: Retrouver et installer les modèles de détection partagés avec CyModelHub.
section: Guide utilisateur
parent: overview
order: 3
sourceRevision: 4
previous: troubleshooting
next:
---

## Installer un détecteur {#install}

La gestion des détecteurs est disponible dans la version Windows.

Installez [CyModelHub](https://github.com/MrMybal/CyModelHub/releases/latest), puis ouvrez **Modèles → Gérer les modèles de détection**. CyTextLab indique si la révision requise d’ALMAnaCH ou de DetectRL-X est installée et affiche son chemin partagé. Si elle manque, choisissez **Télécharger ou reprendre**. Choisissez **Rejoindre l’installation** si un autre client télécharge déjà le modèle. Les poids et le tokenizer occupent environ 1,12 Go par modèle. [Fiche ALMAnaCH](https://huggingface.co/almanach/xlmr-chatgptdetect-noisy) · [Fiche DetectRL-X](https://huggingface.co/WUJUNCHAO/DetectRL-X-XLM-RoBERTa-Detector-All)

CyTextLab ouvre les fichiers partagés sur place après vérification de leur taille et de leur SHA-256 par CyModelHub. Le panneau nécessite le moteur XLM-R. Les modèles existants dans `data/models/` restent utilisables en secours. Les deux exécutables acceptent `--model-cache DIR` pour sélectionner un autre dossier local de secours.

## Choisir le cache de téléchargement {#storage}

CyModelHub gère les emplacements des détecteurs. **Modèles → Stockage de l’installation** concerne le cache de téléchargement de CyToolsCore. Si le service installé dans un dossier personnalisé reste introuvable, renseignez `CYMODELHUB_SERVICE` avec le chemin de `CyModelHubService.exe` avant de démarrer CyTextLab.

Utilisez **Mettre en pause** pour cesser d’attendre le transfert. CyModelHub le poursuit pour les autres clients en attente ou conserve les fichiers partiels pour la prochaine demande.

## Interpréter une détection {#interpret}

Après l’analyse, ouvrez **Signaux IA** et lancez un détecteur, ou **Lancer tous les détecteurs**. Le résultat contient la révision du modèle, le score, le seuil et le nombre de mots évalués. Les outils s’abstiennent sous 50 mots et découpent les textes longs en fenêtres. Examinez chaque score avec la source et son contexte. Les faux positifs et les détections manquées varient selon le corpus et le seuil.
