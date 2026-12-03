"""Melody reduction (Wang, Min & Xia, ICLR 2024), vendored under the MIT licence; see LICENSE."""
from .algo import TrAlgo
from .song_data_structure import McpMusic

__all__ = ["TrAlgo", "McpMusic"]
