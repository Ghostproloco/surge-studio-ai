"""SURGE VOICE LAB - motor local de conversion de voz (RICJURAM STUDIOS).

Se ejecuta en un proceso aparte, con un entorno de Python aislado. No abre
conexiones de red salvo la descarga explicita de los modelos (con su huella
SHA-256 comprobada) y los enlaces que pega la persona (links.py). Nunca envia
audio a ningun sitio.
"""
__version__ = "0.5.0"
