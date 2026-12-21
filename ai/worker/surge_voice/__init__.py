"""SURGE VOICE LAB - motor local de conversion de voz (RICJURAM STUDIOS).

Se ejecuta en un proceso aparte, con un entorno de Python aislado. No abre
conexiones de red salvo la descarga explicita de los modelos base
(fetch-base), que verifica la huella SHA-256 de cada archivo.
"""
__version__ = "0.5.0"
