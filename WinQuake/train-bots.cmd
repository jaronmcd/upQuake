@echo off
rem Trains the bots: train-bots 8 for eight hours. docs\bot-training.md says how.
python "%~dp0tests\train_bots.py" %*
